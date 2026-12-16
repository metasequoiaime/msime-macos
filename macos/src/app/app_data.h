#pragma once

// 参考实现安装程序（installer/msime_setup.iss 的 [Files]）往数据目录放的那些随包数据，macOS 上随
// app bundle 放在 Contents/Resources/app_data 与 Contents/Resources/skins，输入法进程启动时装进数据目录：
//   app_data/*（pinyin.txt、dict_pinyin.dat、helpcodes/、radical/、assets/settings、config.default.toml……）
//       每次覆盖；config.toml 只在不存在时从 config.default.toml 生成（升级不覆盖用户配置）。
//   skins/default 每次覆盖；其他随包皮肤只在数据目录里没有同名目录时复制。
// 词库（msime.db、english.db、others.db、dict_japanese.dat）不随包：由 scripts/fetch-dictionaries.sh
// 从 product-lock.json 锁定的 GitHub release 下载并校验，缺失时 CheckDictionaries 打日志。
namespace AppData
{
void InstallBundledAppData();
// 返回词库是否齐全。
bool CheckDictionaries();
} // namespace AppData
