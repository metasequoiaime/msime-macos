#pragma once

// 中/英文状态的记忆范围（input.ime_mode_scope）。每次 activateServer: 时引擎都会先回到
// default_ime_mode，再由这里决定是否恢复之前的状态：
//   app    按应用分别记忆（参考实现：每个 TSF 宿主有自己的 OPENCLOSE），没用过的应用从默认状态开始
//   global 所有应用沿用最近一次的状态
// 切换到其他输入法时全部忘掉（参考实现：ClientDeactivated），切回来从 default_ime_mode 开始。
// 只在主线程使用。
#include <map>
#include <optional>
#include <string>

namespace msime::imk
{
class ImeModeMemory
{
  public:
    void Remember(const std::string &app, bool chinese)
    {
        apps_[app] = chinese;
        last_ = chinese;
    }

    std::optional<bool> Recall(const std::string &app, bool global) const
    {
        if (global)
            return last_;
        const auto found = apps_.find(app);
        return found == apps_.end() ? std::nullopt : std::optional<bool>(found->second);
    }

    // 应用退出：重新打开后从默认状态开始。
    void ForgetApp(const std::string &app)
    {
        apps_.erase(app);
    }

    void Clear()
    {
        apps_.clear();
        last_.reset();
    }

  private:
    std::map<std::string, bool> apps_;
    std::optional<bool> last_;
};
} // namespace msime::imk
