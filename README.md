# picture-editing

本项目是基于 GitHub 原项目 **EditHere** 的 C++ / Qt6 源码衍生版本，已更名为 **picture-editing**，与原项目无隶属关系。

已移除原项目的远程更新检查、更新源与更新地址。

## 构建（CMake + Qt6）

需要 **CMake 3.24+**、**C++20** 编译器及 **Qt 6.8+**（`Core`、`Gui`、`Widgets`、`Svg`、`Concurrent`、`Network`、`Test`、`Multimedia`、`MultimediaWidgets`）：

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

## 许可与声明

本项目遵循 **PolyForm Noncommercial License 1.0.0**（仅限非商业用途，商业用途需另行取得原作者授权），保留原项目许可与声明文件：

- [LICENSE](LICENSE)
- [NOTICE](NOTICE)
- [LICENSING.md](LICENSING.md)
- [TRADEMARK-POLICY.md](TRADEMARK-POLICY.md)
- [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md)
- [packaging/THIRD-PARTY-NOTICES.md](packaging/THIRD-PARTY-NOTICES.md)
