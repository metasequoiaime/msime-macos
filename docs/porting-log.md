# 移植日志

各模块负责人只在自己那一节追加：对外接口的变化、需要别的模块配合的事项、与参考实现的已知差异。

## engine

- 已移植，`ctest` 29/29 通过（数据目录 `~/Library/Application Support/metasequoiaime`）。
- `ngram/octagram/octagram_gram.cpp`：Win32 文件映射改为 POSIX `mmap`。
- `ngram/CMakeLists.txt`：libc++ 下用 `_LIBCPP_ENABLE_CXX17_REMOVED_UNARY_BINARY_FUNCTION` 编 kenlm。
- `neural/rescore_worker.cpp`：后台打分线程在 macOS 上设为 `QOS_CLASS_UTILITY`（对应 Windows 的 BELOW_NORMAL）。

## platform

## ui

## server-core

## input-pipeline（ipc + IMK 前端）

## voice

## window

## settings

## panels
