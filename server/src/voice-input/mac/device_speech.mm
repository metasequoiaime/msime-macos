#include "device_speech.h"
#include "voice_platform_mac.h"
#include "BackendSpeechAnalyzer.h"

#import <AVFoundation/AVFoundation.h>
#import <Speech/Speech.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>

namespace VoiceInput::Platform
{
namespace
{
SFSpeechRecognizer *Recognizer(const std::string &language)
{
    NSLocale *locale = language == "auto" ? NSLocale.currentLocale :
        [NSLocale localeWithLocaleIdentifier:language == "en" ? @"en-US" : @"zh-CN"];
    SFSpeechRecognizer *recognizer = [[SFSpeechRecognizer alloc] initWithLocale:locale];
    if (!recognizer.supportsOnDeviceRecognition)
        return nil;
    // Avoid waiting for a main-queue callback during IMK shutdown.
    recognizer.queue = [[NSOperationQueue alloc] init];
    return recognizer;
}

struct Response
{
    std::mutex mutex;
    std::condition_variable ready;
    bool done = false;
    std::string text;
};

NSString *LocaleIdentifier(const std::string &language)
{
    if (language == "auto")
        return NSLocale.currentLocale.localeIdentifier;
    return language == "en" ? @"en-US" : @"zh-CN";
}

std::string TranscribeWithSpeechAnalyzer(const std::vector<float> &samples, unsigned sampleRate,
                                         NSString *locale, const std::function<bool()> &cancelled,
                                         std::string &error)
{
    auto response = std::make_shared<Response>();
    id<MSIMEBackendSpeechAnalyzerSession> analyzer =
        MSIMEStartBackendSpeechAnalyzer(locale, ^(NSString *text, BOOL final) {
          if (!final)
              return;
          std::lock_guard lock(response->mutex);
          if (response->done)
              return;
          if (text.length && text.UTF8String)
              response->text = text.UTF8String;
          response->done = true;
          response->ready.notify_one();
        });
    if (!analyzer)
        return {};
    auto *format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sampleRate channels:1];
    auto *pcm = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:(AVAudioFrameCount)samples.size()];
    if (!pcm.floatChannelData)
    {
        [analyzer cancel];
        error = "无法创建语音缓冲区";
        return {};
    }
    pcm.frameLength = pcm.frameCapacity;
    std::memcpy(pcm.floatChannelData[0], samples.data(), samples.size() * sizeof(float));
    [analyzer appendBuffer:pcm];
    [analyzer finishAudio];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    std::unique_lock lock(response->mutex);
    while (!response->done)
    {
        if (cancelled() || std::chrono::steady_clock::now() >= deadline)
        {
            lock.unlock();
            [analyzer cancel];
            error = "设备端识别取消或超时";
            return {};
        }
        response->ready.wait_for(lock, std::chrono::milliseconds(100));
    }
    if (response->text.empty())
        error = "设备端未识别到语音";
    return response->text;
}
}

bool PrepareDeviceSpeech(const std::string &language)
{
    @autoreleasepool
    {
        switch ([SFSpeechRecognizer authorizationStatus])
        {
        case SFSpeechRecognizerAuthorizationStatusNotDetermined:
            dispatch_async(dispatch_get_main_queue(), ^{
                [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus status) {
                    ShowNotice(status == SFSpeechRecognizerAuthorizationStatusAuthorized ?
                        L"已允许语音识别，请再次开始语音输入。" : L"未允许语音识别。", false);
                }];
            });
            return false;
        case SFSpeechRecognizerAuthorizationStatusAuthorized:
            break;
        default:
            ShowNotice(L"请在“系统设置 → 隐私与安全性 → 语音识别”中允许“水杉”。", true);
            return false;
        }
        if (!Recognizer(language))
        {
            ShowNotice(L"当前语言的设备端语音识别不可用，请检查系统听写语言和离线资源。", true);
            return false;
        }
        return true;
    }
}

std::string TranscribeOnDevice(const std::vector<float> &samples, unsigned sampleRate,
                               const std::string &language, const std::function<bool()> &cancelled,
                               std::string &error)
{
    @autoreleasepool
    {
        error.clear();
        if (samples.empty() || samples.size() > UINT32_MAX || !sampleRate || cancelled())
            return {};
        if (@available(macOS 26.0, *))
        {
            std::string analyzer_text =
                TranscribeWithSpeechAnalyzer(samples, sampleRate, LocaleIdentifier(language), cancelled, error);
            if (!analyzer_text.empty() || !error.empty())
                return analyzer_text;
        }
        SFSpeechRecognizer *recognizer = Recognizer(language);
        if (!recognizer || [SFSpeechRecognizer authorizationStatus] != SFSpeechRecognizerAuthorizationStatusAuthorized)
        {
            error = "设备端语音识别不可用";
            return {};
        }
        auto *request = [[SFSpeechAudioBufferRecognitionRequest alloc] init];
        request.requiresOnDeviceRecognition = YES;
        request.shouldReportPartialResults = NO;
        request.addsPunctuation = YES;
        auto *format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sampleRate channels:1];
        auto *pcm = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:(AVAudioFrameCount)samples.size()];
        if (!pcm.floatChannelData)
        {
            error = "无法创建语音缓冲区";
            return {};
        }
        pcm.frameLength = pcm.frameCapacity;
        std::memcpy(pcm.floatChannelData[0], samples.data(), samples.size() * sizeof(float));
        auto response = std::make_shared<Response>();
        auto *task = [recognizer recognitionTaskWithRequest:request resultHandler:^(SFSpeechRecognitionResult *result, NSError *failure) {
            if (!result.isFinal && !failure)
                return;
            std::lock_guard lock(response->mutex);
            if (response->done)
                return;
            if (result.isFinal && result.bestTranscription.formattedString.length)
                response->text = result.bestTranscription.formattedString.UTF8String;
            response->done = true;
            response->ready.notify_one();
        }];
        if (!task)
        {
            error = "无法启动设备端语音识别";
            return {};
        }
        [request appendAudioPCMBuffer:pcm];
        [request endAudio];
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        std::unique_lock lock(response->mutex);
        while (!response->done)
        {
            if (cancelled() || std::chrono::steady_clock::now() >= deadline)
            {
                lock.unlock();
                [task cancel];
                error = "设备端识别取消或超时";
                return {};
            }
            response->ready.wait_for(lock, std::chrono::milliseconds(100));
        }
        if (response->text.empty())
            error = "设备端未识别到语音";
        return response->text;
    }
}
}
