#pragma once

// 参考实现安装程序（installer/msime_setup.iss 的 [Files]）往数据目录放的那些随包数据，macOS 上随
// app bundle 放在 Contents/Resources/app_data 与 Contents/Resources/skins，输入法进程启动时装进数据目录：
//   app_data/*（pinyin.txt、dict_pinyin.dat、helpcodes/、radical/、assets/settings、config.default.toml……）
//       每次覆盖；config.toml 只在不存在时从 config.default.toml 生成（升级不覆盖用户配置）。
//   skins/default 每次覆盖；其他随包皮肤内容与随包一致就不动，不同则先把用户同名目录改名成
//   <id>.bak（已有就用 <id>.2.bak……）再复制新版本，与 Windows 安装器一致。
// 词库（msime.db、english.db、others.db）由 scripts/fetch-dictionaries.sh 从 product-lock.json
// 锁定的 GitHub release 下载校验，并由 build-others-symbols.py 给 others.db 补上符号表；BUNDLE_DICTIONARIES=1
// 时随 app 分发，缺失时 CheckDictionaries 打日志。升级时保留已学词库，只给旧的 others.db 补建符号表。
// 五笔、英文随包的是空表，日语、注音不随包，都在设置的「词库」页按需下载（settings/dictionary_packs.h）。
namespace AppData
{
void InstallBundledAppData();
// 返回词库是否齐全。
bool CheckDictionaries();
} // namespace AppData
