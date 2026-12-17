// msime-input-source：scripts/install.sh 用的输入源工具（TISRegisterInputSource / TISEnableInputSource）。
//   msime-input-source register [bundle路径]   注册
//   msime-input-source enable                  启用本输入法的全部输入源
//   msime-input-source select                  切换到本输入法
//   msime-input-source list                    列出本输入法的输入源及状态
#import <Foundation/Foundation.h>

#include <cstdio>
#include <string>

#include "platform/mac/input_source.h"

using namespace msime::mac::input_source;

int main(int argc, const char *argv[])
{
    @autoreleasepool
    {
        const std::string command = argc > 1 ? argv[1] : "list";
        if (command == "register")
        {
            const bool ok = RegisterBundle(argc > 2 ? argv[2] : std::string());
            std::printf("register: %s\n", ok ? "ok" : "failed");
            return ok ? 0 : 1;
        }
        if (command == "enable")
        {
            const bool ok = EnableAll();
            std::printf("enable: %s\n", ok ? "ok" : "not all sources enabled");
            return ok ? 0 : 1;
        }
        if (command == "select")
        {
            const bool ok = SelectPrimary();
            std::printf("select: %s\n", ok ? "ok" : "failed");
            return ok ? 0 : 1;
        }
        const auto sources = SourcesForBundle();
        for (const SourceInfo &info : sources)
        {
            std::printf("%s enabled=%d selected=%d mode=%d language=%s name=%s\n", info.id.c_str(), info.enabled, info.selected,
                        info.is_input_mode, info.language.c_str(), info.localized_name.c_str());
        }
        if (sources.empty())
            std::printf("no input sources registered for %s\n", kBundleId);
        return sources.empty() ? 2 : 0;
    }
}
