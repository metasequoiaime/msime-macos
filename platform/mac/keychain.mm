#include "keychain.h"

#include "crypto.h"

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <cstdlib>
#include <mutex>
#include <unistd.h>

// SecAccess / SecTrustedApplication 被标为弃用，但在不签团队证书、不带 keychain-access-groups
// 授权的情况下，它们是让两个不同的 app（输入法与设置）共用一个钥匙串项而不弹框的唯一途径。
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace msime::mac::keychain
{
namespace
{
// METASEQUOIA_IME_KEYCHAIN_PATH 指定的私有钥匙串；没设时为 nullptr（用默认搜索列表 / 登录钥匙串）。
SecKeychainRef OverrideKeychain()
{
    static SecKeychainRef keychain = [] () -> SecKeychainRef {
        const char *path = std::getenv("METASEQUOIA_IME_KEYCHAIN_PATH");
        if (path == nullptr || path[0] != '/')
            return nullptr;
        SecKeychainRef ref = nullptr;
        if (access(path, F_OK) == 0)
        {
            if (SecKeychainOpen(path, &ref) != errSecSuccess)
                return nullptr;
        }
        else if (SecKeychainCreate(path, 0, "", false, nullptr, &ref) != errSecSuccess)
        {
            return nullptr;
        }
        SecKeychainUnlock(ref, 0, "", true);
        return ref;
    }();
    return keychain;
}

NSMutableDictionary *BaseQuery(const std::string &service, const std::string &account)
{
    NSMutableDictionary *query = [NSMutableDictionary dictionary];
    if (SecKeychainRef keychain = OverrideKeychain())
        query[(__bridge id)kSecMatchSearchList] = @[ (__bridge id)keychain ];
    query[(__bridge id)kSecClass] = (__bridge id)kSecClassGenericPassword;
    query[(__bridge id)kSecAttrService] = [NSString stringWithUTF8String:service.c_str()];
    query[(__bridge id)kSecAttrAccount] = [NSString stringWithUTF8String:account.c_str()];
    return query;
}

SecAccessRef CreateAccess(const std::string &service, const std::vector<std::string> &trusted_app_paths)
{
    NSMutableArray *trusted = [NSMutableArray array];
    SecTrustedApplicationRef self_app = nullptr;
    if (SecTrustedApplicationCreateFromPath(nullptr, &self_app) == errSecSuccess && self_app)
        [trusted addObject:(__bridge_transfer id)self_app];
    for (const std::string &path : trusted_app_paths)
    {
        SecTrustedApplicationRef app = nullptr;
        if (SecTrustedApplicationCreateFromPath(path.c_str(), &app) == errSecSuccess && app)
            [trusted addObject:(__bridge_transfer id)app];
    }
    SecAccessRef access = nullptr;
    NSString *label = [NSString stringWithUTF8String:service.c_str()];
    if (SecAccessCreate((__bridge CFStringRef)label, (__bridge CFArrayRef)trusted, &access) != errSecSuccess)
        return nullptr;
    return access;
}

std::mutex &KeyMutex()
{
    static std::mutex mutex;
    return mutex;
}
} // namespace

namespace
{
std::optional<std::vector<std::uint8_t>> ReadWithStatus(const std::string &service, const std::string &account,
                                                        OSStatus &status)
{
    @autoreleasepool
    {
        NSMutableDictionary *query = BaseQuery(service, account);
        query[(__bridge id)kSecReturnData] = @YES;
        query[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
        CFTypeRef result = nullptr;
        status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
        if (status != errSecSuccess || result == nullptr)
            return std::nullopt;
        NSData *data = (__bridge_transfer NSData *)result;
        const auto *bytes = static_cast<const std::uint8_t *>(data.bytes);
        return std::vector<std::uint8_t>(bytes, bytes + data.length);
    }
}

OSStatus AddItem(const std::string &service, const std::string &account, const std::vector<std::uint8_t> &data,
                 const std::vector<std::string> &trusted_app_paths)
{
    @autoreleasepool
    {
        NSMutableDictionary *item = BaseQuery(service, account);
        [item removeObjectForKey:(__bridge id)kSecMatchSearchList];
        if (SecKeychainRef keychain = OverrideKeychain())
            item[(__bridge id)kSecUseKeychain] = (__bridge id)keychain;
        item[(__bridge id)kSecValueData] = [NSData dataWithBytes:data.data() length:data.size()];
        item[(__bridge id)kSecAttrLabel] = [NSString stringWithUTF8String:service.c_str()];
        item[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleAfterFirstUnlock;
        SecAccessRef access = CreateAccess(service, trusted_app_paths);
        if (access)
            item[(__bridge id)kSecAttrAccess] = (__bridge_transfer id)access;
        return SecItemAdd((__bridge CFDictionaryRef)item, nullptr);
    }
}
} // namespace

std::optional<std::vector<std::uint8_t>> Read(const std::string &service, const std::string &account)
{
    OSStatus status = errSecSuccess;
    return ReadWithStatus(service, account, status);
}

bool Write(const std::string &service, const std::string &account, const std::vector<std::uint8_t> &data,
           const std::vector<std::string> &trusted_app_paths)
{
    @autoreleasepool
    {
        NSData *payload = [NSData dataWithBytes:data.data() length:data.size()];
        NSMutableDictionary *query = BaseQuery(service, account);
        NSDictionary *update = @{(__bridge id)kSecValueData : payload};
        const OSStatus status = SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)update);
        if (status == errSecSuccess)
            return true;
        if (status != errSecItemNotFound)
            return false;

        return AddItem(service, account, data, trusted_app_paths) == errSecSuccess;
    }
}

void SetUserInteractionAllowed(bool allowed)
{
    SecKeychainSetUserInteractionAllowed(allowed);
}

bool Remove(const std::string &service, const std::string &account)
{
    @autoreleasepool
    {
        NSMutableDictionary *query = BaseQuery(service, account);
        const OSStatus status = SecItemDelete((__bridge CFDictionaryRef)query);
        return status == errSecSuccess || status == errSecItemNotFound;
    }
}

std::optional<std::vector<std::uint8_t>> GetOrCreateRandomKey(const std::string &service, const std::string &account,
                                                              std::size_t size,
                                                              const std::vector<std::string> &trusted_app_paths)
{
    std::lock_guard lock(KeyMutex());
    OSStatus status = errSecSuccess;
    if (auto existing = ReadWithStatus(service, account, status); existing && existing->size() == size)
        return existing;
    // 用户拒绝授权、钥匙串锁定等读取失败不等于密钥不存在。这时绝不能生成新密钥覆盖旧的，否则已保存的凭证全都解不开。
    if (status != errSecSuccess && status != errSecItemNotFound)
        return std::nullopt;
    std::vector<std::uint8_t> key(size);
    if (!crypto::RandomBytes(key.data(), key.size()))
        return std::nullopt;
    if (status == errSecItemNotFound)
    {
        // 只新增、不更新：另一个进程抢先建好时保留它那份，下面重新读取。
        const OSStatus added = AddItem(service, account, key, trusted_app_paths);
        if (added != errSecSuccess && added != errSecDuplicateItem)
            return std::nullopt;
    }
    else if (!Write(service, account, key, trusted_app_paths))
    {
        return std::nullopt; // 已有条目的长度不对
    }
    // 两个进程可能同时生成：以钥匙串里最终落下的那一份为准。
    if (auto stored = Read(service, account); stored && stored->size() == size)
        return stored;
    return std::nullopt;
}
} // namespace msime::mac::keychain
