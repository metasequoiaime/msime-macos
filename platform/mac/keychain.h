#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// 登录钥匙串里的通用密码项（kSecClassGenericPassword），用来存放本机凭证加密密钥。
// 对应参考实现里 DPAPI 隐含的「当前用户的主密钥」。实现在 keychain.mm（Security.framework）。
namespace msime::mac::keychain
{
// 读 service/account 对应的密码数据。不存在或读取失败返回 nullopt。
std::optional<std::vector<std::uint8_t>> Read(const std::string &service, const std::string &account);

// 写入（存在时覆盖）。trusted_app_paths 里的 .app / 可执行文件与当前进程一起进入该项的访问控制
// 列表，它们之后读取时不弹授权框（输入法进程与设置 app 共用一把密钥）。
bool Write(const std::string &service, const std::string &account, const std::vector<std::uint8_t> &data,
           const std::vector<std::string> &trusted_app_paths = {});

// 是否允许钥匙串弹出授权框（SecKeychainSetUserInteractionAllowed，进程级）。不允许时需要授权的读写
// 直接失败（errSecInteractionNotAllowed），不会阻塞调用线程。默认允许。
void SetUserInteractionAllowed(bool allowed);

// 测试 / 隔离运行：METASEQUOIA_IME_KEYCHAIN_PATH 指向一个钥匙串文件时，所有读写都只在那个文件里
// 进行（不存在就以空密码新建并解锁），不碰用户的登录钥匙串。
//
// 删除。不存在也算成功。
bool Remove(const std::string &service, const std::string &account);

// 读出已有的密钥；没有时生成 size 字节随机数写入后返回。失败返回 nullopt。
std::optional<std::vector<std::uint8_t>> GetOrCreateRandomKey(const std::string &service, const std::string &account,
                                                              std::size_t size,
                                                              const std::vector<std::string> &trusted_app_paths = {});
} // namespace msime::mac::keychain
