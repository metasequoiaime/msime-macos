#include "websocket_mac.h"

#import <Foundation/Foundation.h>

#include <atomic>
#include <mutex>

@interface MsimeVoiceWebSocketDelegate : NSObject <NSURLSessionWebSocketDelegate>
@property(nonatomic, strong) dispatch_semaphore_t openSemaphore;
@property(atomic) BOOL opened;
@property(atomic) BOOL finished;
@end

@implementation MsimeVoiceWebSocketDelegate
- (void)URLSession:(NSURLSession *)session
          webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
    didOpenWithProtocol:(NSString *)protocol
{
    self.opened = YES;
    dispatch_semaphore_signal(self.openSemaphore);
}

- (void)URLSession:(NSURLSession *)session
       webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)closeCode
              reason:(NSData *)reason
{
    self.finished = YES;
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error
{
    self.finished = YES;
    // Wakes a Connect that is still waiting for the upgrade (failed handshake, TLS, DNS...).
    dispatch_semaphore_signal(self.openSemaphore);
}
@end

namespace VoiceInput::Mac
{
struct WebSocketConnection::Impl
{
    NSURLSession *session = nil;
    NSURLSessionWebSocketTask *task = nil;
    MsimeVoiceWebSocketDelegate *delegate = nil;
    std::atomic<bool> closed{false};
    std::mutex close_mutex;
};

namespace
{
constexpr int64_t kReceiveTimeoutSeconds = 30;

NSString *ToNSString(const std::string &value)
{
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}

NSDictionary *ProxyDictionary(const WebSocketProxy &proxy)
{
    if (proxy.mode == "none")
        return @{};
    if (proxy.mode != "custom" || proxy.server.empty())
        return nil; // system settings
    const std::size_t colon = proxy.server.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= proxy.server.size())
        return nil;
    NSString *host = ToNSString(proxy.server.substr(0, colon));
    NSNumber *port = @(std::atoi(proxy.server.substr(colon + 1).c_str()));
    return @{
        (NSString *)kCFNetworkProxiesHTTPEnable : @YES,
        (NSString *)kCFNetworkProxiesHTTPProxy : host,
        (NSString *)kCFNetworkProxiesHTTPPort : port,
        (NSString *)kCFNetworkProxiesHTTPSEnable : @YES,
        (NSString *)kCFNetworkProxiesHTTPSProxy : host,
        (NSString *)kCFNetworkProxiesHTTPSPort : port,
    };
}
} // namespace

WebSocketConnection::WebSocketConnection() : impl_(std::make_unique<Impl>())
{
}

WebSocketConnection::~WebSocketConnection()
{
    Close();
}

bool WebSocketConnection::Connect(const std::string &url,
                                  const std::vector<std::pair<std::string, std::string>> &headers,
                                  const WebSocketProxy &proxy, double timeout_seconds)
{
    @autoreleasepool
    {
        NSURL *ns_url = [NSURL URLWithString:ToNSString(url)];
        if (!ns_url)
            return false;
        NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:ns_url];
        request.timeoutInterval = timeout_seconds;
        for (const auto &[name, value] : headers)
        {
            NSString *header_name = ToNSString(name);
            NSString *header_value = ToNSString(value);
            if (!header_name || !header_value)
                return false;
            [request setValue:header_value forHTTPHeaderField:header_name];
        }
        NSURLSessionConfiguration *configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.timeoutIntervalForRequest = timeout_seconds;
        configuration.connectionProxyDictionary = ProxyDictionary(proxy);
        configuration.HTTPCookieStorage = nil;
        configuration.URLCache = nil;

        MsimeVoiceWebSocketDelegate *delegate = [[MsimeVoiceWebSocketDelegate alloc] init];
        delegate.openSemaphore = dispatch_semaphore_create(0);
        NSOperationQueue *queue = [[NSOperationQueue alloc] init];
        queue.maxConcurrentOperationCount = 1;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration delegate:delegate delegateQueue:queue];
        NSURLSessionWebSocketTask *task = [session webSocketTaskWithRequest:request];
        // Doubao responses are small JSON frames; keep the 1 MiB bound of the HTTP paths.
        task.maximumMessageSize = 1024 * 1024;
        impl_->session = session;
        impl_->task = task;
        impl_->delegate = delegate;
        [task resume];

        const long waited = dispatch_semaphore_wait(
            delegate.openSemaphore, dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(timeout_seconds * NSEC_PER_SEC)));
        if (waited != 0 || !delegate.opened)
        {
            Close();
            return false;
        }
        return true;
    }
}

bool WebSocketConnection::SendBinary(const std::uint8_t *data, std::size_t size)
{
    if (impl_->closed.load() || !impl_->task)
        return false;
    @autoreleasepool
    {
        NSData *payload = [NSData dataWithBytes:data length:size];
        NSURLSessionWebSocketMessage *message = [[NSURLSessionWebSocketMessage alloc] initWithData:payload];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block BOOL ok = NO;
        [impl_->task sendMessage:message
               completionHandler:^(NSError *error) {
                 ok = error == nil;
                 dispatch_semaphore_signal(done);
               }];
        // The completion always fires (with an error after cancellation).
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        return ok;
    }
}

bool WebSocketConnection::Receive(std::vector<std::uint8_t> &message)
{
    message.clear();
    if (impl_->closed.load() || !impl_->task)
        return false;
    @autoreleasepool
    {
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block NSData *data = nil;
        __block BOOL ok = NO;
        [impl_->task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage *received, NSError *error) {
          if (!error && received)
          {
              ok = YES;
              if (received.type == NSURLSessionWebSocketMessageTypeData)
                  data = received.data;
              else
                  data = [received.string dataUsingEncoding:NSUTF8StringEncoding];
          }
          dispatch_semaphore_signal(done);
        }];
        // WinHttpSetTimeouts gave the reference a 30 s receive timeout; mirror it so a server that
        // never sends the final frame cannot park the client forever.
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kReceiveTimeoutSeconds * NSEC_PER_SEC)) != 0)
        {
            Close();
            dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
            return false;
        }
        if (!ok)
            return false;
        if (data.length)
        {
            const auto *bytes = static_cast<const std::uint8_t *>(data.bytes);
            message.assign(bytes, bytes + data.length);
        }
        return true;
    }
}

void WebSocketConnection::Close()
{
    std::lock_guard<std::mutex> lock(impl_->close_mutex);
    if (impl_->closed.exchange(true))
        return;
    @autoreleasepool
    {
        if (impl_->task)
            [impl_->task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
        // The session retains its delegate until invalidated.
        if (impl_->session)
            [impl_->session invalidateAndCancel];
    }
}

int WebSocketConnection::HandshakeStatus() const
{
    NSURLResponse *response = impl_->task.response;
    if ([response isKindOfClass:[NSHTTPURLResponse class]])
        return static_cast<int>(static_cast<NSHTTPURLResponse *>(response).statusCode);
    return 0;
}
} // namespace VoiceInput::Mac
