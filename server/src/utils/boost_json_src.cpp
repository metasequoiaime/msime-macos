// macOS 新增：Boost.JSON 的实现。参考实现链接 vcpkg 编好的 Boost::json；本仓只用 Boost 头文件
// （docs/PORTING.md），按 Boost.JSON 的 header-only 用法在恰好一个翻译单元里包含 src.hpp。
// 整个产品只能有这一份：链接 msime_server_core 的目标都从这里拿到 boost::json 的符号，
// 别的模块不要再包含 boost/json/src.hpp，否则会重复定义。
#include <boost/json/src.hpp>
