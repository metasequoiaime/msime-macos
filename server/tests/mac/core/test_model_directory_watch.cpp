// 模型目录监视：没有变化时不重新列目录，但任何增、删、改名都要在下一次检查时发现。
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "src/session/model_path_cache.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>

TEST_CASE(model_directory_watch_notices_every_name_change)
{
    namespace fs = std::filesystem;
    const fs::path root = test::TempRoot() / ("msime-model-watch-" + std::to_string(getpid()));
    fs::remove_all(root);
    ModelDirectoryWatch watch;
    REQUIRE(!watch.Unchanged(root / "models"));
    REQUIRE(!watch.Unchanged(root / "models"));
    fs::create_directories(root / "models" / "a");

    const auto settled = [&] { return !watch.Unchanged(root / "models") && watch.Unchanged(root / "models"); };
    // 目录 mtime 精确到纳秒，隔一小会儿就能和上一次区分开。
    const auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(5)); };
    REQUIRE(settled());
    pause();
    std::ofstream(root / "models" / "a" / "x.part").put('x');
    REQUIRE(settled());
    pause();
    fs::rename(root / "models" / "a" / "x.part", root / "models" / "a" / "x.gram");
    REQUIRE(settled());
    pause();
    fs::create_directories(root / "models" / "b");
    REQUIRE(settled());
    pause();
    std::ofstream(root / "models" / "b" / "y").put('y');
    REQUIRE(settled());
    pause();
    fs::remove(root / "models" / "a" / "x.gram");
    REQUIRE(settled());
    pause();
    fs::remove_all(root / "models" / "b");
    REQUIRE(settled());
    fs::remove_all(root / "models");
    REQUIRE(!watch.Unchanged(root / "models"));
    fs::remove_all(root);
}
