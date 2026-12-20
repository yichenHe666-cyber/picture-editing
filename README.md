picture-editing

picture-editing 是一款基于 C++ + Qt 6 + CMake 构建的 Windows 原生桌面截屏、长截屏、图像批注、本地 OCR 与 AI 视觉反馈工具。

它面向日常截图沟通、UI/设计走查以及 AI Coding Agent 协作场景：让你用框选、标注和批注快速表达“画面里哪里需要修改”，并一键导出带编号标注图与结构化 JSON 反馈，直接交给大模型或命令行 Agent 处理。

核心特性

1. 桌面截屏与长截屏

区域截屏与实时取色：基于 Windows 原生图形接口（DXGI / D3D11）实现低延迟抓屏，取景框采用青白极光角标与放大镜取色器，支持 HEX / RGB / HSV / HSL 多种颜色格式切换。

滚动长截屏拼接：支持纵向与横向滚动长截屏自动拼接，实时显示当前视口位置并支持首尾裁切微调。

2. 画布批注与流畅交互

精准视觉标注：支持点选、框选、区域标注与多条批注管理，支持高分屏（100% / 125% / 150% / 200% DPI）清晰缩放与撤销/重做。

抓手画板拖动（Hand Tool）：工具栏内置仿 PDF 阅读器风格的抓手图标，可平滑拖动画布与视口，查看高分辨率截图更顺手。

极光磨砂玻璃界面（Aurora Frosted Glass）：采用深海青绿与星际紫流动极光背景、悬浮毛玻璃工具栏与右侧卡片布局，支持深色 / 浅色双主题切换与中英文界面。

3. AI 视觉反馈与结构化导出

AI 视觉反馈面板：右侧独立悬浮卡片统一管理局部位置批注与全局修改意见。

一键喂给 AI：支持一键 复制 AI 反馈与图片、AI 解析、查看/复制 JSON，输出包含坐标、批注内容、页面上下文与编号标注图的完整反馈包。

隐私保护选项：支持在导出给 AI 的上下文中自动过滤敏感窗口标题。

4. Windows 原生离线 OCR

直接通过 WinRT ABI 调用系统内置的 Windows.Media.Ocr 引擎完成本地文字识别，无需额外下载外部 OCR 运行时或联网上传图片。

5. 命令行工具与 MCP Server 集成

内置独立的 picture-editing-cli 可执行程序，支持：

导出项目文件为结构化 JSON 与带标注预览图（支持内嵌图片或纯文本模式）

批量图片集（Image Set）清单处理

标准输入输出（stdio）MCP Server 模式，便于直接接入支持 MCP 的 AI Agent 工具链

6. 工程文件与系统托盘常驻

.edithere 项目文件：支持保存包含原图、全部批注与上下文的工程文件，启动时自动注册 Windows 文件关联与自定义图标，双击即可继续编辑。

系统托盘与全局快捷键：支持最小化常驻托盘，并可在设置窗口自定义全局截屏快捷键与应用内快捷键。

技术栈与目录结构

语言与框架：C++20、Qt 6（Qt Widgets / Gui / Core / Network / Multimedia）

构建工具：CMake + Ninja（Windows MinGW-w64 GCC）

原生能力：Windows DXGI / D3D11 捕获、Windows.Media.Ocr、Win32 全局热键与文件关联

cpp-annotator/
├── app/                # 桌面主程序与 CLI/MCP 源码
│   ├── editor.cpp      # 主编辑器窗口、悬浮工具栏与右侧 AI 视觉反馈面板
│   ├── canvas.cpp      # 画布渲染、标注交互与抓手拖动画板
│   ├── overlay.cpp     # 截屏遮罩、极光取景框与放大镜
│   ├── capturetoolbar.cpp # 截屏悬浮工具栏与长截屏预览
│   ├── settingsdialog.cpp # 极光磨砂设置弹窗（快捷键、外观、AI 配置等）
│   ├── ocr_win.cpp     # Windows.Media.Ocr 原生本地 OCR
│   ├── cli.cpp         # picture-editing-cli 入口
│   ├── cli_mcp.cpp     # stdio MCP Server 实现
│   └── cli_imageset.cpp# 图片集清单工具
├── features/
│   └── ai-text/        # AI 文本与反馈组装模块
├── assets/
│   ├── icons/          # 多尺寸应用图标（.ico / .png）与 AI 面板徽标
│   └── ui-icons/       # 界面 SVG 图标资源
├── packaging/          # Windows 资源脚本（图标与版本信息嵌入）
├── tests/              # 基于 QtTest / CTest 的自动化测试套件
└── CMakeLists.txt      # CMake 构建与 Qt 资源打包配置


本地构建与运行（Windows）

环境要求

Windows 10 / 11（64 位）

Qt 6.8+（MinGW 64-bit）

MinGW-w64 GCC（支持 C++20）

CMake 与 Ninja

编译步骤

# 配置并编译全部目标
cmake -B build -G Ninja
cmake --build build -j 8


编译完成后会生成：

build/picture-editing.exe：桌面端主程序

build/picture-editing-cli.exe：命令行与 MCP Server 工具

提示：独立运行 build/picture-editing.exe 时，请确保 build/ 目录下已包含 Qt 的 platforms/ 和 imageformats/ 插件目录（如 qjpeg.dll），以支持完整窗口渲染及 JPG/PNG 等多格式图片读写。

运行单元测试

ctest --test-dir build --output-on-failure
