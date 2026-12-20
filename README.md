# picture-editing

本项目是基于 GitHub 项目 **EditHere** 的 C++ 衍生版本，优化了原python实现版本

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
