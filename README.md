# picture-editing

本项目是受 GitHub 原项目 **EditHere** 启发编写的 **C++20 + Win32 API + GDI+** 版本，现已更名为 **picture-editing**。无第三方库依赖，支持加载图片、剪贴板粘贴、示例商城画布、点批注、框批注、像素级智能选块、大爆炸布局移动与缩放、撤销/重做、规则校验、统计分析，以及导出兼容 `feedback-minimal-4` 协议的 JSON 与 `.ehproj` 项目文件。

## 类设计与面向对象架构

1. **批注多态体系 (`src/Annotation.h` / `src/Annotation.cpp`)**
   - `Annotation`：抽象基类，封装 `id`、`number`、长度受限（10000 字）的 `comment` 状态及统一编号徽章绘制，声明 `kind()`、`detailText()`、`bounds()`、`hitTest()`、`translate()`、`paintHole()`、`paint()`、`isMoved()`、`canResetMovement()`、`resetMovement()`、`displacement()`、`validateSelf()`、`toFeedback()`、`toProject()`、`clone()` 等虚接口与工厂方法 `fromProject()`。
   - `PointAnnotation`：点批注（圆点命中测试与红色序号徽章）。
   - `RegionAnnotation`：框批注（支持源区域 `source` 与大爆炸目标区域 `target`，支持四角手柄缩放与空洞/移动内容/连接箭头绘制）。
   - `GlobalAnnotation`：全局意见（无几何区域，作用于整张画面）。
2. **命令模式与观察者接口 (`src/Commands.h/cpp`, `src/AnnotationDocument.h/cpp`, `src/CanvasView.h/cpp`)**
   - `Command` 抽象基类及 `AddAnnotationCommand`、`DeleteAnnotationCommand`、`ClearAllCommand`、`ModifyAnnotationCommand` 四个子类。
   - `CommandHistory` 封装 `undo_`/`redo_` 双栈（深度上限 300 步，防止长时间运行内存无限增长）。
   - `DocumentObserver` 与 `CanvasListener` 抽象接口解耦文档、画布与主窗口，由 `MainWindow` 实现并在状态变更时同步 UI。
3. **Win32 窗口与应用封装 (`src/Window.h/cpp`, `src/Win32Helper.h/cpp`, `src/main.cpp`)**
   - `Window` 基类封装窗口句柄注册与消息分发，统一在 `staticWndProc` 边界捕获 C++ 异常以保证 GUI 不崩溃。
   - `Clipboard` 与 `FileDialog` 封装系统剪贴板读写与打开/保存文件对话框。
   - `Application` 封装 GDI+ 会话生命周期、命令行启动加载与主消息循环。
   - `CanvasView`（`src/CanvasView.h/cpp`）：双缓冲 GDI+ 渲染、缩放与平移变换（`ViewTransform`）、拖拽/缩放/微调交互、智能选块悬停高亮。
   - `MainWindow`（`src/MainWindow.h/cpp`）：主窗口布局、菜单栏、快捷键、批注列表、意见自动保存、文件拖拽与剪贴板交互。
4. **核心业务与数据处理**
   - `JsonValue` / `JsonParser` / `JsonError`（`src/Json.h/cpp`）：自研递归下降 JSON 解析器（支持 UTF-8、`\\uXXXX` 与代理对、深度限制）与保序序列化器。
   - `AnnotationDocument`（`src/AnnotationDocument.h/cpp`）：封装批注集合所有权、自动重编号、分层渲染 `render()`、容量与坐标上限（1000 条、32767px）、修改标记。
   - `BlockDetector`（`src/BlockDetector.h/cpp`）：基于 `Bitmap::LockBits` 直接读取截图像素，结合 RGB 量化连通域、通道梯度边缘与双向一维膨胀，识别按钮/卡片/文字块。
   - `FeedbackValidator`（`src/FeedbackValidator.h/cpp`）：基于批注多态自检与跨批注规则进行导出前校验（空意见拦截、出界校验、缩放比例提醒、重复意见与 IoU ≥ 0.8 重复框选警告）。
   - `AnnotationStatistics`（`src/AnnotationStatistics.h/cpp`）：使用坐标压缩扫描线算法计算所有框选并集面积（重叠部分不重复计数）、覆盖率、平均意见长度及最大位移。
   - `ProjectSerializer` / `FeedbackExporter`（`src/Serialization.h/cpp`）：`.ehproj` 项目读写（含同目录图片重定位）与 `feedback-minimal-4` 导出。
   - `TextUtil` / `FileUtil`（`src/TextUtil.h/cpp`）：UTF-8/UTF-16 转换、空白处理、路径解析与安全写文件。

## 编译与运行

### 方式一：g++ 直接编译
```powershell
cd cpp-annotator
g++ -std=c++20 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -static-libgcc -static-libstdc++ -mwindows `
  src/main.cpp src/MainWindow.cpp src/CanvasView.cpp src/Window.cpp src/Win32Helper.cpp src/ImageResource.cpp `
  src/BlockDetector.cpp src/Annotation.cpp src/AnnotationDocument.cpp src/Commands.cpp `
  src/FeedbackValidator.cpp src/Serialization.cpp src/AnnotationStatistics.cpp `
  src/Json.cpp src/TextUtil.cpp `
  -lgdiplus -lgdi32 -luser32 -lcomdlg32 -lcomctl32 -lshell32 -o build/picture-editing.exe
```

### 方式二：CMake 构建
```powershell
cd cpp-annotator
cmake -B build -G "MinGW Makefiles"
cmake --build build
ctest --test-dir build --output-on-failure
```
