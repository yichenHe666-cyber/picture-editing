#include "MainWindow.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "AnnotationStatistics.h"
#include "FeedbackValidator.h"
#include "ScreenCapture.h"
#include "Serialization.h"
#include "TextUtil.h"
#include "Win32Helper.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

MainWindow::MainWindow() : canvas_(doc_, history_, image_) {}

int MainWindow::dp(int px) const {
    return DpiHelper::scale(px, dpi_);
}

MainWindow::~MainWindow() {
    if (accel_ != nullptr) {
        DestroyAcceleratorTable(accel_);
        accel_ = nullptr;
    }
    if (uiFont_ != nullptr) {
        DeleteObject(uiFont_);
        uiFont_ = nullptr;
    }
    if (boldFont_ != nullptr) {
        DeleteObject(boldFont_);
        boldFont_ = nullptr;
    }
}

bool MainWindow::createMain(HINSTANCE instance, int cmdShow) {
    instance_ = instance;
    const wchar_t* className = L"PictureEditingMainWindow";
    if (!registerClass(instance, className, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1),
                       LoadCursorW(nullptr, IDC_ARROW))) {
        return false;
    }
    createMenus();

    const UINT initDpi = DpiHelper::windowDpi(nullptr);
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int initW = std::min(DpiHelper::scale(1360, initDpi),
                               std::max(DpiHelper::scale(980, initDpi), screenW - DpiHelper::scale(80, initDpi)));
    const int initH = std::min(DpiHelper::scale(860, initDpi),
                               std::max(DpiHelper::scale(640, initDpi), screenH - DpiHelper::scale(80, initDpi)));
    const int initX = std::max(0, (screenW - initW) / 2);
    const int initY = std::max(0, (screenH - initH) / 2);

    if (create(instance, className, L"picture-editing (C++ 原生图形版)",
               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0, initX, initY, initW, initH, nullptr, menuBar_) == nullptr) {
        return false;
    }

    ACCEL accels[] = {
        {FCONTROL | FVIRTKEY, 'O', ID_FILE_OPEN_IMAGE},
        {FCONTROL | FVIRTKEY, 'V', ID_FILE_PASTE_IMAGE},
        {FCONTROL | FVIRTKEY, 'N', ID_FILE_NEW_SAMPLE},
        {FCONTROL | FSHIFT | FVIRTKEY, 'O', ID_FILE_OPEN_PROJECT},
        {FCONTROL | FVIRTKEY, 'S', ID_FILE_SAVE_PROJECT},
        {FCONTROL | FVIRTKEY, 'E', ID_FILE_EXPORT_JSON},
        {FCONTROL | FSHIFT | FVIRTKEY, 'C', ID_FILE_COPY_ANNOTATED},
        {FCONTROL | FVIRTKEY, 'Z', ID_EDIT_UNDO},
        {FCONTROL | FVIRTKEY, 'Y', ID_EDIT_REDO},
        {FCONTROL | FVIRTKEY, 'G', ID_EDIT_ADD_GLOBAL},
        {FCONTROL | FVIRTKEY, 'I', ID_EDIT_EMBED_IMAGE},
        {FVIRTKEY, VK_DELETE, ID_EDIT_DELETE},
        {FCONTROL | FVIRTKEY, VK_OEM_PLUS, ID_VIEW_ZOOM_IN},
        {FCONTROL | FVIRTKEY, VK_ADD, ID_VIEW_ZOOM_IN},
        {FCONTROL | FVIRTKEY, VK_OEM_MINUS, ID_VIEW_ZOOM_OUT},
        {FCONTROL | FVIRTKEY, VK_SUBTRACT, ID_VIEW_ZOOM_OUT},
        {FCONTROL | FVIRTKEY, '0', ID_VIEW_FIT},
        {FCONTROL | FVIRTKEY, '1', ID_VIEW_ACTUAL_SIZE},
        {FCONTROL | FVIRTKEY, 'H', ID_VIEW_HIDE_ANNOTATIONS},
        {FCONTROL | FVIRTKEY, VK_RETURN, ID_ACTION_SAVE_COMMENT},
        {FVIRTKEY, VK_F5, ID_ANALYZE_VALIDATE},
        {FVIRTKEY, VK_F6, ID_ANALYZE_STATS},
        {FVIRTKEY, VK_F1, ID_HELP_USAGE},
    };
    accel_ = CreateAcceleratorTableW(accels, static_cast<int>(sizeof(accels) / sizeof(accels[0])));

    ShowWindow(hwnd(), cmdShow);
    UpdateWindow(hwnd());
    openSampleCanvas();
    return true;
}

void MainWindow::createMenus() {
    menuBar_ = CreateMenu();

    HMENU fileMenu = CreatePopupMenu();
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_OPEN_IMAGE, L"打开图片(&O)...\tCtrl+O");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_CAPTURE_SCREEN, L"区域截图(&S)...\tAlt+Shift+2");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_PASTE_IMAGE, L"粘贴剪贴板图片(&P)\tCtrl+V");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_NEW_SAMPLE, L"新建示例画布(&N)\tCtrl+N");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_OPEN_PROJECT, L"打开项目(.ehproj)...\tCtrl+Shift+O");
    recentMenu_ = CreatePopupMenu();
    AppendMenuW(fileMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(recentMenu_), L"最近打开(&R)");
    rebuildRecentMenu();
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_SAVE_PROJECT, L"保存项目(&S)\tCtrl+S");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_SAVE_PROJECT_AS, L"项目另存为(&A)...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_EXPORT_JSON, L"导出反馈 JSON(&E)...\tCtrl+E");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_COPY_JSON, L"复制反馈 JSON 与图片(&C)");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_COPY_ANNOTATED, L"复制带批注图片(&M)\tCtrl+Shift+C");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_EXPORT_PREVIEW, L"导出批注预览图(PNG)...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_EXIT, L"退出(&X)\tAlt+F4");

    HMENU editMenu = CreatePopupMenu();
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_UNDO, L"撤销(&U)\tCtrl+Z");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_REDO, L"重做(&R)\tCtrl+Y");
    AppendMenuW(editMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_ADD_GLOBAL, L"添加全局意见(&G)\tCtrl+G");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_EMBED_IMAGE, L"嵌入贴图(&I)...\tCtrl+I");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_DELETE, L"删除选中批注(&D)\tDelete");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_RESET_MOVE, L"复原大爆炸位移(&M)");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_RESET_ALL_MOVES, L"全部复原位移(&A)");
    AppendMenuW(editMenu, MF_STRING, ID_EDIT_CLEAR_ALL, L"清空全部批注(&L)");

    HMENU toolMenu = CreatePopupMenu();
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_SELECT, L"选择 / 平移(&S)\t1");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_POINT, L"点批注(&P)\t2");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_REGION, L"框批注(&R)\t3");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_SMART, L"智能选块(&B)\t4");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_EXPLODE, L"大爆炸布局移动(&E)\t5");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_ARROW, L"箭头批注(&A)\t6");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_BRUSH, L"画笔批注(&K)\t7");
    AppendMenuW(toolMenu, MF_STRING, ID_TOOL_MOSAIC, L"马赛克打码(&M)\t8");
    AppendMenuW(toolMenu, MF_SEPARATOR, 0, nullptr);
    HMENU sensMenu = CreatePopupMenu();
    AppendMenuW(sensMenu, MF_STRING, ID_SMART_SENS_LOW, L"低（大块合并）");
    AppendMenuW(sensMenu, MF_STRING, ID_SMART_SENS_MEDIUM, L"中（默认平衡）");
    AppendMenuW(sensMenu, MF_STRING, ID_SMART_SENS_HIGH, L"高（精细小控件）");
    AppendMenuW(toolMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(sensMenu), L"智能选块灵敏度(&N)");
    AppendMenuW(toolMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(toolMenu, MF_STRING, ID_VIEW_ZOOM_IN, L"放大(&I)\tCtrl++");
    AppendMenuW(toolMenu, MF_STRING, ID_VIEW_ZOOM_OUT, L"缩小(&O)\tCtrl+-");
    AppendMenuW(toolMenu, MF_STRING, ID_VIEW_FIT, L"适应窗口(&F)\tCtrl+0");
    AppendMenuW(toolMenu, MF_STRING, ID_VIEW_ACTUAL_SIZE, L"原图 1:1 / 适应窗口(&1)\tCtrl+1");
    AppendMenuW(toolMenu, MF_STRING, ID_VIEW_HIDE_ANNOTATIONS, L"隐藏批注(&H)\tCtrl+H");

    HMENU analyzeMenu = CreatePopupMenu();
    AppendMenuW(analyzeMenu, MF_STRING, ID_ANALYZE_VALIDATE, L"校验反馈业务规则(&V)\tF5");
    AppendMenuW(analyzeMenu, MF_STRING, ID_ANALYZE_STATS, L"查看批注统计报告(&S)\tF6");

    HMENU helpMenu = CreatePopupMenu();
    AppendMenuW(helpMenu, MF_STRING, ID_HELP_USAGE, L"操作指南(&U)\tF1");
    AppendMenuW(helpMenu, MF_STRING, ID_HELP_ABOUT, L"关于(&A)");

    AppendMenuW(menuBar_, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"文件(&F)");
    AppendMenuW(menuBar_, MF_POPUP, reinterpret_cast<UINT_PTR>(editMenu), L"编辑(&E)");
    AppendMenuW(menuBar_, MF_POPUP, reinterpret_cast<UINT_PTR>(toolMenu), L"工具(&T)");
    AppendMenuW(menuBar_, MF_POPUP, reinterpret_cast<UINT_PTR>(analyzeMenu), L"分析(&A)");
    AppendMenuW(menuBar_, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"帮助(&H)");
}

HWND MainWindow::createLabel(const wchar_t* text, bool bold) {
    HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd(), nullptr, instance_,
                             nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? boldFont_ : uiFont_), TRUE);
    return h;
}

HWND MainWindow::createButton(const wchar_t* text, WORD id) {
    HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
                             hwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance_, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    return h;
}

void MainWindow::recreateFonts() {
    const int fontH = -dp(14);
    HFONT newUi = CreateFontW(fontH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                              L"Microsoft YaHei UI");
    HFONT newBold = CreateFontW(fontH, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                L"Microsoft YaHei UI");
    const HWND regularControls[] = {
        btnToolSelect_, btnToolPoint_, btnToolRegion_, btnToolSmart_, btnToolExplode_,
        btnToolArrow_,  btnToolBrush_, btnToolMosaic_, btnFit_,       btnZoomIn_,
        btnZoomOut_,    btnUndo_,      btnRedo_,       btnAddGlobal_, btnDelete_,
        btnResetMove_,  btnClear_,     listBox_,       lblDetail_,    commentEdit_,
        btnSaveComment_, btnValidate_, btnStats_,      btnCopyJson_,  btnExportJson_,
        btnSaveProj_,   statusBar_,
    };
    const HWND boldControls[] = {lblTools_, lblList_, lblComment_};
    if (newUi != nullptr) {
        for (HWND ctrl : regularControls) {
            if (ctrl != nullptr) {
                SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(newUi), TRUE);
            }
        }
        if (uiFont_ != nullptr) {
            DeleteObject(uiFont_);
        }
        uiFont_ = newUi;
    }
    if (newBold != nullptr) {
        for (HWND ctrl : boldControls) {
            if (ctrl != nullptr) {
                SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(newBold), TRUE);
            }
        }
        if (boldFont_ != nullptr) {
            DeleteObject(boldFont_);
        }
        boldFont_ = newBold;
    }
}

void MainWindow::createControls(HINSTANCE instance) {
    recreateFonts();

    canvas_.createChild(instance, hwnd());
    canvas_.setListener(this);
    doc_.setObserver(this);

    lblTools_ = createLabel(L"工具模式", true);
    btnToolSelect_ = createButton(L"选择 [1]", ID_TOOL_SELECT);
    btnToolPoint_ = createButton(L"点 [2]", ID_TOOL_POINT);
    btnToolRegion_ = createButton(L"框 [3]", ID_TOOL_REGION);
    btnToolSmart_ = createButton(L"选块 [4]", ID_TOOL_SMART);
    btnToolExplode_ = createButton(L"大爆炸 [5]", ID_TOOL_EXPLODE);
    btnToolArrow_ = createButton(L"箭头 [6]", ID_TOOL_ARROW);
    btnToolBrush_ = createButton(L"画笔 [7]", ID_TOOL_BRUSH);
    btnToolMosaic_ = createButton(L"打码 [8]", ID_TOOL_MOSAIC);

    btnFit_ = createButton(L"适应", ID_VIEW_FIT);
    btnZoomIn_ = createButton(L"放大", ID_VIEW_ZOOM_IN);
    btnZoomOut_ = createButton(L"缩小", ID_VIEW_ZOOM_OUT);
    btnUndo_ = createButton(L"撤销", ID_EDIT_UNDO);
    btnRedo_ = createButton(L"重做", ID_EDIT_REDO);

    btnAddGlobal_ = createButton(L"全局意见", ID_EDIT_ADD_GLOBAL);
    btnDelete_ = createButton(L"删除", ID_EDIT_DELETE);
    btnResetMove_ = createButton(L"复原位移", ID_EDIT_RESET_MOVE);
    btnClear_ = createButton(L"清空", ID_EDIT_CLEAR_ALL);

    lblList_ = createLabel(L"批注列表 (0)", true);
    listBox_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                               0, 0, 10, 10, hwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_CTRL_LIST)),
                               instance, nullptr);
    SendMessageW(listBox_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);

    lblDetail_ = createLabel(L"未选中批注");
    lblComment_ = createLabel(L"修改意见（Ctrl+Enter 确认）", true);
    commentEdit_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, 0, 0, 10, 10,
        hwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_CTRL_COMMENT)), instance, nullptr);
    SendMessageW(commentEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SendMessageW(commentEdit_, EM_SETLIMITTEXT, Annotation::kMaxCommentLength, 0);
    EnableWindow(commentEdit_, FALSE);

    btnSaveComment_ = createButton(L"保存意见", ID_ACTION_SAVE_COMMENT);
    btnValidate_ = createButton(L"规则校验", ID_ANALYZE_VALIDATE);
    btnStats_ = createButton(L"统计报告", ID_ANALYZE_STATS);

    btnCopyJson_ = createButton(L"复制 JSON+图", ID_FILE_COPY_JSON);
    btnExportJson_ = createButton(L"导出 JSON", ID_FILE_EXPORT_JSON);
    btnSaveProj_ = createButton(L"保存项目", ID_FILE_SAVE_PROJECT);

    statusBar_ = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0,
                                 hwnd(), nullptr, instance, nullptr);
    SendMessageW(statusBar_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    syncToolButtons();
    syncSmartSensitivityMenu();
}

void MainWindow::layoutRow(const std::vector<HWND>& controls, int x, int& y, int width, int height, int gap) {
    const int n = static_cast<int>(controls.size());
    if (n <= 0) {
        return;
    }
    const int cellW = (width - gap * (n - 1)) / n;
    int curX = x;
    for (int i = 0; i < n; ++i) {
        const int w = (i == n - 1) ? (x + width - curX) : cellW;
        MoveWindow(controls[static_cast<size_t>(i)], curX, y, w, height, TRUE);
        curX += w + gap;
    }
    y += height + gap;
}

void MainWindow::layoutControls(int width, int height) {
    if (statusBar_ == nullptr) {
        return;
    }
    SendMessageW(statusBar_, WM_SIZE, 0, 0);
    RECT sbRect{};
    GetWindowRect(statusBar_, &sbRect);
    const int sbH = sbRect.bottom - sbRect.top;

    const int parts[3] = {std::max(dp(260), width - dp(360)), std::max(dp(360), width - dp(110)), -1};
    SendMessageW(statusBar_, SB_SETPARTS, 3, reinterpret_cast<LPARAM>(parts));

    const int margin = dp(kMargin);
    const int workH = std::max(dp(200), height - sbH);
    const int panelW = std::min(dp(kPanelWidth), std::max(dp(260), width / 3));
    const int canvasW = std::max(dp(100), width - panelW);
    MoveWindow(canvas_.hwnd(), 0, 0, canvasW, workH, TRUE);

    const int px = canvasW + margin;
    const int pw = std::max(dp(120), panelW - margin * 2);
    const int gap = dp(6);
    const int smallGap = dp(4);
    const int btnH = dp(28);
    const int lblH = dp(20);
    const int detailH = dp(38);
    const int commentH = dp(104);
    int y = margin;

    MoveWindow(lblTools_, px, y, pw, lblH, TRUE);
    y += lblH + smallGap;
    layoutRow({btnToolSelect_, btnToolPoint_, btnToolRegion_, btnToolSmart_}, px, y, pw, btnH, gap);
    layoutRow({btnToolExplode_, btnToolArrow_, btnToolBrush_, btnToolMosaic_}, px, y, pw, btnH, gap);
    layoutRow({btnFit_, btnZoomIn_, btnZoomOut_, btnUndo_, btnRedo_}, px, y, pw, btnH, gap);
    layoutRow({btnAddGlobal_, btnDelete_, btnResetMove_, btnClear_}, px, y, pw, btnH, gap);

    // 底部区域从下往上计算，中间弹性空间全部给批注列表。
    const int bottomFixed = (btnH + gap) * 2 + commentH + gap + lblH + smallGap + detailH + gap;
    const int listY = y + lblH + smallGap;
    const int listH = std::max(dp(90), workH - margin - bottomFixed - listY);

    MoveWindow(lblList_, px, y, pw, lblH, TRUE);
    MoveWindow(listBox_, px, listY, pw, listH, TRUE);
    y = listY + listH + gap;

    MoveWindow(lblDetail_, px, y, pw, detailH, TRUE);
    y += detailH + gap;

    MoveWindow(lblComment_, px, y, pw, lblH, TRUE);
    y += lblH + smallGap;
    MoveWindow(commentEdit_, px, y, pw, commentH, TRUE);
    y += commentH + gap;

    layoutRow({btnSaveComment_, btnValidate_, btnStats_}, px, y, pw, btnH, gap);
    layoutRow({btnCopyJson_, btnExportJson_, btnSaveProj_}, px, y, pw, btnH, gap);
}

// ------------------------------------------------------------------ 观察者接口

void MainWindow::onDocumentChanged() {
    ++docChangeSeq_;
    syncUiFromDocument();
}

void MainWindow::onSelectionChanged(int id) {
    commitCommentEdit();
    syncSelectionPanel();
    selectListById(id);
}

void MainWindow::onAnnotationCreated(int) {
    syncSelectionPanel();
    SetFocus(commentEdit_);
}

void MainWindow::onStatusMessage(const std::wstring& message) {
    setStatus(message);
}

void MainWindow::onErrorMessage(const std::wstring& message) {
    showError(L"操作错误", message);
}

// ------------------------------------------------------------------ 界面同步

void MainWindow::selectListById(int id) {
    updatingUi_ = true;
    int foundIndex = -1;
    if (id >= 0) {
        const int count = static_cast<int>(SendMessageW(listBox_, LB_GETCOUNT, 0, 0));
        for (int i = 0; i < count; ++i) {
            if (static_cast<int>(SendMessageW(listBox_, LB_GETITEMDATA, i, 0)) == id) {
                foundIndex = i;
                break;
            }
        }
    }
    SendMessageW(listBox_, LB_SETCURSEL, foundIndex, 0);
    updatingUi_ = false;
}

void MainWindow::syncUiFromDocument() {
    updatingUi_ = true;
    const int curSelId = canvas_.selectedId();
    SendMessageW(listBox_, LB_RESETCONTENT, 0, 0);
    int selectIdx = -1;
    for (size_t i = 0; i < doc_.count(); ++i) {
        const Annotation* a = doc_.at(i);
        const std::wstring text = a->summary();
        const LRESULT idx = SendMessageW(listBox_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        if (idx >= 0) {
            SendMessageW(listBox_, LB_SETITEMDATA, static_cast<WPARAM>(idx), static_cast<LPARAM>(a->id()));
            if (a->id() == curSelId) {
                selectIdx = static_cast<int>(idx);
            }
        }
    }
    if (selectIdx >= 0) {
        SendMessageW(listBox_, LB_SETCURSEL, selectIdx, 0);
    } else if (curSelId >= 0) {
        canvas_.select(-1);
    }
    updatingUi_ = false;

    const std::wstring title = L"批注列表 (" + std::to_wstring(doc_.count()) + L")";
    SetWindowTextW(lblList_, title.c_str());

    EnableWindow(btnUndo_, history_.canUndo());
    EnableWindow(btnRedo_, history_.canRedo());
    EnableWindow(btnClear_, !doc_.empty());

    syncSelectionPanel();
    updateTitleAndStatus();
    canvas_.invalidate();
}

void MainWindow::syncSelectionPanel() {
    const Annotation* sel = doc_.findById(canvas_.selectedId());
    updatingUi_ = true;
    if (sel == nullptr) {
        editingId_ = -1;
        commentDirty_ = false;
        SetWindowTextW(lblDetail_, L"未选中批注（点击画布或列表选择）");
        SetWindowTextW(commentEdit_, L"");
        EnableWindow(commentEdit_, FALSE);
        EnableWindow(btnSaveComment_, FALSE);
        EnableWindow(btnDelete_, FALSE);
        EnableWindow(btnResetMove_, FALSE);
    } else {
        const bool preserveDraft = (sel->id() == editingId_ && commentDirty_);
        editingId_ = sel->id();
        SetWindowTextW(lblDetail_, sel->detailText().c_str());
        if (!preserveDraft) {
            commentDirty_ = false;
            SetWindowTextW(commentEdit_, sel->comment().c_str());
        }
        EnableWindow(commentEdit_, TRUE);
        EnableWindow(btnSaveComment_, TRUE);
        EnableWindow(btnDelete_, TRUE);
        EnableWindow(btnResetMove_, sel->canResetMovement());
    }
    updatingUi_ = false;
}

void MainWindow::updateToolButton(HWND btn, const wchar_t* name, Tool target, Tool current) {
    const std::wstring s = (current == target) ? (std::wstring(L"● ") + name) : std::wstring(name);
    SetWindowTextW(btn, s.c_str());
}

void MainWindow::syncToolButtons() {
    const Tool t = canvas_.tool();
    updateToolButton(btnToolSelect_, L"选择 [1]", Tool::Select, t);
    updateToolButton(btnToolPoint_, L"点 [2]", Tool::Point, t);
    updateToolButton(btnToolRegion_, L"框 [3]", Tool::Region, t);
    updateToolButton(btnToolSmart_, L"选块 [4]", Tool::SmartRegion, t);
    updateToolButton(btnToolExplode_, L"大爆炸 [5]", Tool::Explode, t);
    updateToolButton(btnToolArrow_, L"箭头 [6]", Tool::Arrow, t);
    updateToolButton(btnToolBrush_, L"画笔 [7]", Tool::Brush, t);
    updateToolButton(btnToolMosaic_, L"打码 [8]", Tool::Mosaic, t);

    if (menuBar_ != nullptr) {
        CheckMenuRadioItem(menuBar_, ID_TOOL_SELECT, ID_TOOL_MOSAIC,
                           ID_TOOL_SELECT + static_cast<UINT>(t), MF_BYCOMMAND);
    }
}

void MainWindow::syncSmartSensitivityMenu() {
    if (menuBar_ == nullptr) {
        return;
    }
    const UINT id = ID_SMART_SENS_LOW + static_cast<UINT>(canvas_.smartSensitivity());
    CheckMenuRadioItem(menuBar_, ID_SMART_SENS_LOW, ID_SMART_SENS_HIGH, id, MF_BYCOMMAND);
}

void MainWindow::updateTitleAndStatus() {
    std::wstring docName;
    if (!projectPath_.empty()) {
        docName = FileUtil::fileName(projectPath_);
    } else if (!doc_.imagePath().empty()) {
        docName = FileUtil::fileName(doc_.imagePath());
    } else if (doc_.isClipboardCanvas()) {
        docName = L"剪贴板图片";
    } else if (doc_.isSampleCanvas()) {
        docName = L"示例画布";
    } else {
        docName = L"未打开图片";
    }

    std::wstring title = docName;
    if (doc_.isDirty()) {
        title += L" *";
    }
    title += L" - picture-editing (C++)";
    SetWindowTextW(hwnd(), title.c_str());

    if (statusBar_ != nullptr) {
        const std::wstring summary = std::to_wstring(doc_.canvas().width) + L"×" +
                                     std::to_wstring(doc_.canvas().height) + L"  |  批注 " +
                                     std::to_wstring(doc_.count()) + L" 条" +
                                     (doc_.isDirty() ? L"  [未保存]" : L"");
        SendMessageW(statusBar_, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(summary.c_str()));

        const std::wstring zoomStr = std::to_wstring(static_cast<int>(std::lround(canvas_.zoom() * 100))) + L"%";
        SendMessageW(statusBar_, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(zoomStr.c_str()));
    }
}

void MainWindow::setStatus(const std::wstring& text) {
    statusText_ = text;
    if (statusBar_ != nullptr) {
        SendMessageW(statusBar_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(statusText_.c_str()));
        const std::wstring zoomStr = std::to_wstring(static_cast<int>(std::lround(canvas_.zoom() * 100))) + L"%";
        SendMessageW(statusBar_, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(zoomStr.c_str()));
    }
}

void MainWindow::showError(const std::wstring& title, const std::wstring& message) {
    MessageBoxW(hwnd(), message.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
}

// ------------------------------------------------------------------ 文档操作

bool MainWindow::commitCommentEdit() {
    if (!commentDirty_ || editingId_ <= 0) {
        return false;
    }
    Annotation* target = doc_.findById(editingId_);
    if (target == nullptr) {
        commentDirty_ = false;
        return false;
    }
    const int len = GetWindowTextLengthW(commentEdit_);
    std::wstring textBuf(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(commentEdit_, textBuf.data(), len + 1);
    textBuf.resize(static_cast<size_t>(len));

    commentDirty_ = false;
    if (textBuf == target->comment()) {
        return false;
    }
    auto before = target->clone();
    target->setComment(textBuf);
    history_.record(std::make_unique<ModifyAnnotationCommand>(std::move(before), target->clone(), L"编辑修改意见"));
    doc_.notifyChanged();
    setStatus(L"已更新 #" + std::to_wstring(target->number()) + L" 的修改意见");
    return true;
}

void MainWindow::setTool(Tool tool) {
    canvas_.setTool(tool);
    syncToolButtons();
}

std::wstring MainWindow::defaultStem(const wchar_t* sampleFallback) const {
    if (!doc_.imagePath().empty()) {
        return FileUtil::baseName(doc_.imagePath());
    }
    return doc_.isClipboardCanvas() ? L"clipboard" : std::wstring(sampleFallback);
}

void MainWindow::finishWorkspaceLoad(const std::wstring& statusMsg) {
    clearAutoSave();
    lastAutoSavedSeq_ = docChangeSeq_;
    canvas_.fitToWindow();
    setStatus(statusMsg);
}

void MainWindow::resetWorkspace(SizeI size, const std::wstring& imagePath, CanvasSource source,
                                const std::wstring& statusMsg) {
    projectPath_.clear();
    history_.clear();
    canvas_.clearSmartBlockCache();
    doc_.reset(size, imagePath, source);
    finishWorkspaceLoad(statusMsg);
}

void MainWindow::openSampleCanvas() {
    if (!confirmDiscardChanges()) {
        return;
    }
    const SizeI size(1120, 760);
    image_.createSample(size);
    resetWorkspace(size, L"", CanvasSource::Sample,
                   L"已创建示例商城画布，可直接点批注、框批注、智能选块或大爆炸");
}

void MainWindow::openImageFile(const std::wstring& path) {
    if (!confirmDiscardChanges()) {
        return;
    }
    image_.loadFromFile(path);
    resetWorkspace(image_.size(), path, CanvasSource::File, L"已打开图片：" + FileUtil::fileName(path));
    recordRecentFile(path);
}

void MainWindow::openProjectFile(const std::wstring& path) {
    if (!confirmDiscardChanges()) {
        return;
    }
    const std::string bytes = FileUtil::readAll(path);
    ProjectSerializer ser;
    auto loaded = ser.load(bytes, path);

    if (loaded.isSample) {
        image_.createSample(loaded.canvas);
    } else {
        image_.loadFromFile(loaded.imagePath);
    }
    projectPath_ = path;
    history_.clear();
    canvas_.clearSmartBlockCache();
    ser.apply(loaded, doc_);
    finishWorkspaceLoad(L"已打开项目：" + FileUtil::fileName(path));
    recordRecentFile(path);
}

void MainWindow::openFileByPath(const std::wstring& path) {
    if (FileUtil::extensionOf(path) == L".ehproj") {
        openProjectFile(path);
    } else {
        openImageFile(path);
    }
}

bool MainWindow::saveProjectToPath(const std::wstring& path) {
    commitCommentEdit();
    const bool wasClipboard = doc_.isClipboardCanvas();
    ProjectSerializer().saveToFile(doc_, image_, path);
    projectPath_ = path;
    doc_.markClean();
    clearAutoSave();
    lastAutoSavedSeq_ = docChangeSeq_;
    recordRecentFile(path);
    updateTitleAndStatus();
    if (wasClipboard) {
        setStatus(L"项目已保存：" + FileUtil::fileName(path) + L"（已保存配套图片 " +
                  FileUtil::fileName(doc_.imagePath()) + L"）");
    } else {
        setStatus(L"项目已保存：" + FileUtil::fileName(path));
    }
    return true;
}

void MainWindow::enableSessionPersistence(const std::wstring& appDataDir) {
    recentFiles_ = std::make_unique<RecentFiles>(appDataDir);
    recentFiles_->load();
    rebuildRecentMenu();
    autoSave_ = std::make_unique<AutoSaveStore>(appDataDir);
    SetTimer(hwnd(), kAutoSaveTimerId, kAutoSaveIntervalMs, nullptr);
}

void MainWindow::enableGlobalHotKey() {
    RegisterHotKey(hwnd(), kCaptureHotKeyId, MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, '2');
}

bool MainWindow::promptRecoveryIfAvailable() {
    if (!autoSave_ || !autoSave_->hasRecovery()) {
        return false;
    }
    const int res = MessageBoxW(hwnd(), L"检测到上次未正常退出的自动恢复备份，是否恢复上次的批注？",
                                L"恢复未保存的批注", MB_YESNO | MB_ICONQUESTION);
    if (res != IDYES) {
        autoSave_->clear();
        return false;
    }
    try {
        AutoSaveStore::RecoveryData rec = autoSave_->loadRecovery();
        if (rec.project.isSample) {
            image_.createSample(rec.project.canvas);
        } else {
            image_.loadFromFile(rec.project.imagePath);
        }
        history_.clear();
        canvas_.clearSmartBlockCache();
        if (rec.wasClipboard) {
            doc_.reset(rec.project.canvas, L"", CanvasSource::Clipboard);
            for (size_t i = 0; i < rec.project.annotations.size(); ++i) {
                doc_.insert(doc_.count(), std::move(rec.project.annotations[i]));
            }
            doc_.setNextId(rec.project.nextId);
        } else {
            ProjectSerializer().apply(rec.project, doc_);
        }
        doc_.markDirty();
        projectPath_ = rec.originalProjectPath;
        syncUiFromDocument();
        finishWorkspaceLoad(L"已从自动保存备份恢复批注");
        return true;
    } catch (const std::exception& e) {
        autoSave_->clear();
        showError(L"恢复失败", L"无法加载自动保存备份：\r\n" + TextUtil::toWide(e.what()));
        return false;
    }
}

void MainWindow::rebuildRecentMenu() {
    if (recentMenu_ == nullptr) {
        return;
    }
    while (GetMenuItemCount(recentMenu_) > 0) {
        DeleteMenu(recentMenu_, 0, MF_BYPOSITION);
    }
    if (!recentFiles_ || recentFiles_->items().empty()) {
        AppendMenuW(recentMenu_, MF_STRING | MF_GRAYED, 0, L"（无最近文件）");
        return;
    }
    const auto& items = recentFiles_->items();
    for (size_t i = 0; i < items.size() && i < RecentFiles::kMaxEntries; ++i) {
        const std::wstring label =
            L"&" + std::to_wstring(i + 1) + L" " + FileUtil::fileName(items[i]) + L"  (" + items[i] + L")";
        AppendMenuW(recentMenu_, MF_STRING, static_cast<UINT_PTR>(ID_FILE_RECENT_BASE + i), label.c_str());
    }
    AppendMenuW(recentMenu_, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(recentMenu_, MF_STRING, ID_FILE_RECENT_CLEAR, L"清空最近记录(&C)");
}

void MainWindow::recordRecentFile(const std::wstring& path) {
    if (!recentFiles_ || path.empty()) {
        return;
    }
    recentFiles_->add(path);
    rebuildRecentMenu();
}

void MainWindow::clearAutoSave() {
    if (autoSave_) {
        autoSave_->clear();
    }
}

void MainWindow::performAutoSave() {
    if (!autoSave_ || !doc_.hasCanvas() || !doc_.isDirty() || doc_.empty() ||
        docChangeSeq_ == lastAutoSavedSeq_) {
        return;
    }
    try {
        autoSave_->saveSnapshot(doc_, image_, projectPath_);
        lastAutoSavedSeq_ = docChangeSeq_;
    } catch (...) {
    }
}

void MainWindow::onDpiChanged(UINT newDpi, const RECT* suggestedRect) {
    if (newDpi == 0) {
        return;
    }
    dpi_ = newDpi;
    recreateFonts();
    canvas_.setDpi(dpi_);
    if (suggestedRect != nullptr) {
        SetWindowPos(hwnd(), nullptr, suggestedRect->left, suggestedRect->top,
                     suggestedRect->right - suggestedRect->left, suggestedRect->bottom - suggestedRect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT rc{};
    GetClientRect(hwnd(), &rc);
    layoutControls(rc.right, rc.bottom);
}

bool MainWindow::confirmDiscardChanges() {
    commitCommentEdit();
    if (!doc_.isDirty()) {
        return true;
    }
    const int res = MessageBoxW(hwnd(), L"当前批注尚未保存到项目文件，是否先保存？", L"picture-editing",
                                MB_YESNOCANCEL | MB_ICONQUESTION);
    if (res == IDCANCEL) {
        return false;
    }
    if (res == IDYES) {
        return cmdSaveProject(false);
    }
    return true;
}

// ------------------------------------------------------------------ 命令处理

void MainWindow::cmdOpenImage() {
    const std::wstring path = FileDialog::openFile(
        hwnd(), L"打开图片", L"图片文件 (*.png;*.jpg;*.jpeg;*.bmp;*.gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0所有文件 (*.*)\0*.*\0");
    if (!path.empty()) {
        openImageFile(path);
    }
}

void MainWindow::cmdCaptureScreen() {
    if (!confirmDiscardChanges()) {
        return;
    }
    const bool wasVisible = IsWindowVisible(hwnd()) != FALSE;
    const bool wasMinimized = IsIconic(hwnd()) != FALSE;
    if (wasVisible) {
        ShowWindow(hwnd(), SW_HIDE);
        Sleep(150);
    }
    std::unique_ptr<Gdiplus::Bitmap> captured;
    try {
        captured = ScreenCapture::captureRegion(nullptr);
    } catch (...) {
        captured.reset();
    }
    if (wasVisible) {
        ShowWindow(hwnd(), wasMinimized ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(hwnd());
    }
    if (!captured) {
        setStatus(L"已取消区域截图");
        return;
    }
    image_.loadFromBitmap(std::move(captured));
    const SizeI sz = image_.size();
    resetWorkspace(sz, L"", CanvasSource::Clipboard,
                   L"已截图（" + std::to_wstring(sz.width) + L"×" + std::to_wstring(sz.height) + L"），可直接批注");
}

void MainWindow::cmdPasteImage() {
    if (!confirmDiscardChanges()) {
        return;
    }
    image_.loadFromClipboard(hwnd());
    const SizeI sz = image_.size();
    resetWorkspace(sz, L"", CanvasSource::Clipboard,
                   L"已从剪贴板粘贴图片（" + std::to_wstring(sz.width) + L"×" + std::to_wstring(sz.height) + L"）");
}

void MainWindow::cmdOpenProject() {
    const std::wstring path =
        FileDialog::openFile(hwnd(), L"打开项目文件", L"picture-editing 项目 (*.ehproj)\0*.ehproj\0所有文件 (*.*)\0*.*\0");
    if (!path.empty()) {
        openProjectFile(path);
    }
}

bool MainWindow::cmdSaveProject(bool saveAs) {
    commitCommentEdit();
    if (!doc_.hasCanvas()) {
        showError(L"无法保存", L"当前没有打开画布");
        return false;
    }
    std::wstring target = projectPath_;
    if (saveAs || target.empty()) {
        target = FileDialog::saveFile(hwnd(), L"保存项目", L"picture-editing 项目 (*.ehproj)\0*.ehproj\0", L"ehproj",
                                      defaultStem(L"annotation") + L".ehproj");
        if (target.empty()) {
            return false;
        }
    }
    return saveProjectToPath(target);
}

bool MainWindow::runExportValidation() {
    commitCommentEdit();
    const auto issues = FeedbackValidator().validate(doc_);
    if (issues.empty()) {
        return true;
    }
    const std::wstring report = FeedbackValidator::format(issues, doc_);
    if (FeedbackValidator::hasErrors(issues)) {
        MessageBoxW(hwnd(), (L"存在阻塞导出的错误，请先修正：\r\n\r\n" + report).c_str(), L"导出前校验未通过",
                    MB_OK | MB_ICONERROR);
        return false;
    }
    const int res = MessageBoxW(hwnd(), (report + L"\r\n存在上述警告，是否仍继续导出？").c_str(), L"校验警告",
                                MB_YESNO | MB_ICONWARNING);
    return res == IDYES;
}

void MainWindow::cmdExportFeedbackJson() {
    if (!runExportValidation()) {
        return;
    }
    const std::wstring path = FileDialog::saveFile(hwnd(), L"导出反馈 JSON", L"JSON 文件 (*.json)\0*.json\0", L"json",
                                                   defaultStem() + L".feedback.json");
    if (path.empty()) {
        return;
    }
    const auto bundle = FeedbackExporter().exportBundle(doc_, image_, path);
    setStatus(L"已导出 feedback-minimal-4 JSON：" + FileUtil::fileName(bundle.jsonPath) + L" + 图片 " +
              bundle.imageFileName);
}

void MainWindow::cmdCopyFeedbackJson() {
    if (!runExportValidation()) {
        return;
    }
    const std::wstring tempRoot = FileUtil::tempDirectory();
    if (tempRoot.empty()) {
        showError(L"复制失败", L"无法定位系统临时目录");
        return;
    }
    const std::wstring bundleDir = FileUtil::joinPath(tempRoot, L"picture-editing\\clipboard");
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(bundleDir), ec);
    if (ec) {
        showError(L"复制失败", L"无法创建临时导出目录");
        return;
    }

    const std::wstring activeImg = doc_.imagePath();
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(bundleDir), ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::wstring ext = FileUtil::extensionOf(entry.path().wstring());
        if (ext != L".json" && ext != L".png") {
            continue;
        }
        if (!activeImg.empty() &&
            TextUtil::toLower(entry.path().lexically_normal().wstring()) ==
                TextUtil::toLower(std::filesystem::path(activeImg).lexically_normal().wstring())) {
            continue;
        }
        std::error_code rmEc;
        std::filesystem::remove(entry.path(), rmEc);
    }

    const std::wstring bundleJsonPath = FileUtil::joinPath(bundleDir, defaultStem() + L".feedback.json");
    const auto bundle = FeedbackExporter().exportBundle(doc_, image_, bundleJsonPath);

    if (Clipboard::copyFeedbackBundle(hwnd(), TextUtil::toWide(bundle.json), {bundle.jsonPath, bundle.imagePath})) {
        setStatus(L"已复制反馈 JSON 与图片文件（" + FileUtil::fileName(bundle.jsonPath) + L" + " +
                  bundle.imageFileName + L"）到剪贴板");
    } else {
        showError(L"复制失败", L"无法写入系统剪贴板");
    }
}

void MainWindow::cmdCopyAnnotatedImage() {
    commitCommentEdit();
    if (!doc_.hasCanvas() || !image_.isLoaded()) {
        showError(L"无法复制", L"当前没有打开画布");
        return;
    }
    auto rendered = image_.renderAnnotatedBitmap(doc_);
    if (Clipboard::copyImage(hwnd(), rendered.get())) {
        setStatus(L"已复制带批注图片（无损 PNG + 位图）到剪贴板");
    } else {
        showError(L"复制失败", L"无法写入系统剪贴板，可改用“导出批注预览图”保存 PNG");
    }
}

void MainWindow::cmdExportPreviewPng() {
    commitCommentEdit();
    if (!doc_.hasCanvas() || !image_.isLoaded()) {
        showError(L"无法导出", L"当前没有打开画布");
        return;
    }
    const std::wstring path = FileDialog::saveFile(hwnd(), L"导出批注预览图", L"PNG 图片 (*.png)\0*.png\0", L"png",
                                                   defaultStem() + L"_annotated.png");
    if (path.empty()) {
        return;
    }
    image_.saveAnnotatedPreviewPng(path, doc_);
    setStatus(L"已导出批注预览图：" + FileUtil::fileName(path));
}

void MainWindow::cmdAddGlobalAnnotation() {
    commitCommentEdit();
    if (!doc_.hasCanvas()) {
        showError(L"提示", L"请先打开图片或新建示例画布");
        return;
    }
    auto g = std::make_unique<GlobalAnnotation>(doc_.allocateId());
    const int id = g->id();
    history_.execute(std::make_unique<AddAnnotationCommand>(std::move(g)), doc_);
    canvas_.select(id);
    syncSelectionPanel();
    selectListById(id);
    SetFocus(commentEdit_);
    setStatus(L"已添加全局意见，请在右侧输入总体修改建议");
}

void MainWindow::embedImageFile(const std::wstring& path) {
    commitCommentEdit();
    if (!doc_.hasCanvas()) {
        showError(L"无法嵌入贴图", L"请先打开图片或新建画布");
        return;
    }
    auto bmp = ImageResource::loadBitmapFromFile(path);
    const SizeI nat(static_cast<int>(bmp->GetWidth()), static_cast<int>(bmp->GetHeight()));
    const SizeI canvas = doc_.canvas();
    const double maxW = std::max(32.0, canvas.width * 0.5);
    const double maxH = std::max(32.0, canvas.height * 0.5);
    const double scale = std::min({1.0, maxW / std::max(1, nat.width), maxH / std::max(1, nat.height)});
    const int w = std::max(EmbeddedImageAnnotation::kMinSize, static_cast<int>(std::lround(nat.width * scale)));
    const int h = std::max(EmbeddedImageAnnotation::kMinSize, static_cast<int>(std::lround(nat.height * scale)));
    const int offset = (doc_.embeddedImageCount() % 8) * 24;
    const int x1 = (canvas.width - w) / 2 + offset;
    const int y1 = (canvas.height - h) / 2 + offset;
    const RectI rect = RectI(x1, y1, x1 + w, y1 + h).keptInside(canvas);

    auto emb = std::make_unique<EmbeddedImageAnnotation>(doc_.allocateId(), path, FileUtil::fileName(path), nat, rect,
                                                         0.0, std::move(bmp));
    const int id = emb->id();
    history_.execute(std::make_unique<AddAnnotationCommand>(std::move(emb)), doc_);
    canvas_.select(id);
    syncSelectionPanel();
    selectListById(id);
    setStatus(L"已嵌入贴图：" + FileUtil::fileName(path) + L"（拖动 8 向手柄缩放，顶部圆点旋转，说明可留空）");
}

void MainWindow::cmdEmbedImage() {
    const std::wstring path = FileDialog::openFile(
        hwnd(), L"嵌入贴图", L"图片文件 (*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff\0所有文件 (*.*)\0*.*\0");
    if (!path.empty()) {
        embedImageFile(path);
    }
}

void MainWindow::cmdDeleteSelected() {
    commitCommentEdit();
    const int id = canvas_.selectedId();
    if (id <= 0 || doc_.findById(id) == nullptr) {
        return;
    }
    history_.execute(std::make_unique<DeleteAnnotationCommand>(id), doc_);
    canvas_.select(-1);
    syncSelectionPanel();
    setStatus(L"已删除选中批注（Ctrl+Z 可撤销）");
}

void MainWindow::cmdResetMovement() {
    commitCommentEdit();
    Annotation* sel = doc_.findById(canvas_.selectedId());
    if (sel == nullptr || !sel->canResetMovement()) {
        return;
    }
    auto before = sel->clone();
    sel->resetMovement();
    history_.record(std::make_unique<ModifyAnnotationCommand>(std::move(before), sel->clone(), L"复原大爆炸位移"));
    doc_.notifyChanged();
    setStatus(L"已复原框批注到原始位置");
}

void MainWindow::cmdResetAllMovements() {
    commitCommentEdit();
    if (!doc_.hasMovedRegions()) {
        setStatus(L"当前没有需要复原的大爆炸位移");
        return;
    }
    history_.execute(std::make_unique<ResetAllMovementsCommand>(), doc_);
    setStatus(L"已全部复原大爆炸位移（Ctrl+Z 可撤销）");
}

void MainWindow::cmdToggleHideAnnotations() {
    const bool next = !canvas_.hideAnnotations();
    canvas_.setHideAnnotations(next);
    if (menuBar_ != nullptr) {
        CheckMenuItem(menuBar_, ID_VIEW_HIDE_ANNOTATIONS, MF_BYCOMMAND | (next ? MF_CHECKED : MF_UNCHECKED));
    }
}

void MainWindow::cmdClearAll() {
    commitCommentEdit();
    if (doc_.empty()) {
        return;
    }
    if (MessageBoxW(hwnd(), L"确定清空全部批注吗？（可通过 Ctrl+Z 撤销）", L"清空确认",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    history_.execute(std::make_unique<ClearAllCommand>(), doc_);
    canvas_.select(-1);
    syncSelectionPanel();
    setStatus(L"已清空全部批注");
}

void MainWindow::cmdValidate() {
    commitCommentEdit();
    const auto issues = FeedbackValidator().validate(doc_);
    const std::wstring msg = FeedbackValidator::format(issues, doc_);
    MessageBoxW(hwnd(), msg.c_str(), L"业务规则校验结果",
                FeedbackValidator::hasErrors(issues) ? (MB_OK | MB_ICONERROR) : (MB_OK | MB_ICONINFORMATION));
}

void MainWindow::cmdShowStats() {
    commitCommentEdit();
    if (!doc_.hasCanvas()) {
        MessageBoxW(hwnd(), L"尚未打开画布。", L"批注统计报告", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const AnnotationStatistics stats(doc_);
    MessageBoxW(hwnd(), stats.format().c_str(), L"批注统计报告", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::cmdShowUsage() {
    const wchar_t* text =
        L"picture-editing (C++ 原生桌面版) 操作指南：\r\n\r\n"
        L"1. 打开图片(Ctrl+O)、区域截图(Alt+Shift+2)、粘贴图片(Ctrl+V)、拖入图片（按住 Ctrl 拖入可作为贴图嵌入）。\r\n"
        L"2. 选择工具模式：\r\n"
        L"   [1] 选择：移动批注/贴图、8 向手柄缩放（Shift 等比缩放）、贴图顶部圆点旋转（Shift 按 15° 吸附）。\r\n"
        L"   [2] 点批注；[3] 框批注；[4] 智能选块（滚轮切换嵌套候选、单击选块、拖动直接拉子框、Shift 多选）。\r\n"
        L"   [5] 大爆炸（重叠优先小组件，支持全部复原位移）；[6] 箭头；[7] 画笔；[8] 马赛克。\r\n"
        L"3. 支持嵌入贴图(Ctrl+I，最多 32 张，说明可留空) 与隐藏批注(Ctrl+H，保留贴图画面)。\r\n"
        L"4. 缩放视图：Ctrl+滚轮、Ctrl++ / - / 0 适应、Ctrl+1 切换原图 1:1；空格或中键拖拽平移。\r\n"
        L"5. 规则校验(F5)、统计(F6)、复制带批注图片(Ctrl+Shift+C)、导出 feedback-minimal-4 JSON(Ctrl+E) 或保存 .ehproj(Ctrl+S)。";
    MessageBoxW(hwnd(), text, L"操作指南", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::cmdShowAbout() {
    const wchar_t* text =
        L"picture-editing - C++ 面向对象图片批注与布局反馈工具\r\n\r\n"
        L"核心自研模块（C++20 / Win32 / GDI+）：\r\n"
        L"• 自定义 JSON 解析与序列化引擎 (JsonValue / JsonParser)\r\n"
        L"• 批注多态体系 (Annotation -> Point / Region / Global)\r\n"
        L"• 观察者接口与命令模式撤销栈 (DocumentObserver / CanvasListener / CommandHistory)\r\n"
        L"• 像素级智能选块检测器 (BlockDetector)\r\n"
        L"• 业务规则校验与扫描线覆盖率统计 (FeedbackValidator / AnnotationStatistics)\r\n"
        L"• 兼容 feedback-minimal-4 协议导出";
    MessageBoxW(hwnd(), text, L"关于 picture-editing", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::onCommand(WORD id, WORD notifyCode) {
    if (id == ID_CTRL_LIST && notifyCode == LBN_SELCHANGE && !updatingUi_) {
        commitCommentEdit();
        const LRESULT sel = SendMessageW(listBox_, LB_GETCURSEL, 0, 0);
        int annId = -1;
        if (sel != LB_ERR) {
            annId = static_cast<int>(SendMessageW(listBox_, LB_GETITEMDATA, static_cast<WPARAM>(sel), 0));
        }
        canvas_.select(annId);
        syncSelectionPanel();
        return;
    }
    if (id == ID_CTRL_COMMENT && notifyCode == EN_CHANGE && !updatingUi_) {
        commentDirty_ = true;
        return;
    }
    if (id == ID_CTRL_COMMENT && notifyCode == EN_KILLFOCUS && !updatingUi_) {
        commitCommentEdit();
        return;
    }
    if (id >= ID_FILE_RECENT_BASE && id < ID_FILE_RECENT_BASE + static_cast<WORD>(RecentFiles::kMaxEntries)) {
        if (recentFiles_) {
            const size_t idx = static_cast<size_t>(id - ID_FILE_RECENT_BASE);
            if (idx < recentFiles_->items().size()) {
                const std::wstring target = recentFiles_->items()[idx];
                if (!FileUtil::exists(target)) {
                    MessageBoxW(hwnd(), (L"找不到文件，已从最近列表移除：\r\n" + target).c_str(), L"最近打开",
                                MB_OK | MB_ICONWARNING);
                    recentFiles_->remove(target);
                    rebuildRecentMenu();
                } else {
                    openFileByPath(target);
                }
            }
        }
        return;
    }
    if (id == ID_FILE_RECENT_CLEAR) {
        if (recentFiles_) {
            recentFiles_->clear();
            rebuildRecentMenu();
        }
        return;
    }

    switch (id) {
        case ID_FILE_OPEN_IMAGE: cmdOpenImage(); break;
        case ID_FILE_CAPTURE_SCREEN: cmdCaptureScreen(); break;
        case ID_FILE_PASTE_IMAGE: cmdPasteImage(); break;
        case ID_FILE_NEW_SAMPLE: openSampleCanvas(); break;
        case ID_FILE_OPEN_PROJECT: cmdOpenProject(); break;
        case ID_FILE_SAVE_PROJECT: cmdSaveProject(false); break;
        case ID_FILE_SAVE_PROJECT_AS: cmdSaveProject(true); break;
        case ID_FILE_EXPORT_JSON: cmdExportFeedbackJson(); break;
        case ID_FILE_COPY_JSON: cmdCopyFeedbackJson(); break;
        case ID_FILE_COPY_ANNOTATED: cmdCopyAnnotatedImage(); break;
        case ID_FILE_EXPORT_PREVIEW: cmdExportPreviewPng(); break;
        case ID_FILE_EXIT: PostMessageW(hwnd(), WM_CLOSE, 0, 0); break;

        case ID_EDIT_UNDO:
            commitCommentEdit();
            if (history_.undo(doc_)) {
                setStatus(L"已撤销");
            }
            break;
        case ID_EDIT_REDO:
            commitCommentEdit();
            if (history_.redo(doc_)) {
                setStatus(L"已重做");
            }
            break;
        case ID_EDIT_DELETE: cmdDeleteSelected(); break;
        case ID_EDIT_RESET_MOVE: cmdResetMovement(); break;
        case ID_EDIT_RESET_ALL_MOVES: cmdResetAllMovements(); break;
        case ID_EDIT_CLEAR_ALL: cmdClearAll(); break;
        case ID_EDIT_ADD_GLOBAL: cmdAddGlobalAnnotation(); break;
        case ID_EDIT_EMBED_IMAGE: cmdEmbedImage(); break;

        case ID_TOOL_SELECT: setTool(Tool::Select); break;
        case ID_TOOL_POINT: setTool(Tool::Point); break;
        case ID_TOOL_REGION: setTool(Tool::Region); break;
        case ID_TOOL_SMART: setTool(Tool::SmartRegion); break;
        case ID_TOOL_EXPLODE: setTool(Tool::Explode); break;
        case ID_TOOL_ARROW: setTool(Tool::Arrow); break;
        case ID_TOOL_BRUSH: setTool(Tool::Brush); break;
        case ID_TOOL_MOSAIC: setTool(Tool::Mosaic); break;

        case ID_SMART_SENS_LOW:
            canvas_.setSmartSensitivity(BlockDetector::Sensitivity::Low);
            syncSmartSensitivityMenu();
            break;
        case ID_SMART_SENS_MEDIUM:
            canvas_.setSmartSensitivity(BlockDetector::Sensitivity::Medium);
            syncSmartSensitivityMenu();
            break;
        case ID_SMART_SENS_HIGH:
            canvas_.setSmartSensitivity(BlockDetector::Sensitivity::High);
            syncSmartSensitivityMenu();
            break;

        case ID_VIEW_ZOOM_IN:
            canvas_.zoomBy(1.2);
            updateTitleAndStatus();
            break;
        case ID_VIEW_ZOOM_OUT:
            canvas_.zoomBy(1.0 / 1.2);
            updateTitleAndStatus();
            break;
        case ID_VIEW_FIT:
            canvas_.fitToWindow();
            updateTitleAndStatus();
            break;
        case ID_VIEW_ACTUAL_SIZE:
            canvas_.toggleActualSizeAndFit();
            updateTitleAndStatus();
            break;
        case ID_VIEW_HIDE_ANNOTATIONS: cmdToggleHideAnnotations(); break;

        case ID_ANALYZE_VALIDATE: cmdValidate(); break;
        case ID_ANALYZE_STATS: cmdShowStats(); break;
        case ID_ACTION_SAVE_COMMENT: commitCommentEdit(); break;
        case ID_HELP_USAGE: cmdShowUsage(); break;
        case ID_HELP_ABOUT: cmdShowAbout(); break;
        default: break;
    }
}

void MainWindow::onDropFiles(HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> paths;
    for (UINT i = 0; i < count; ++i) {
        const UINT len = DragQueryFileW(drop, i, nullptr, 0);
        if (len > 0) {
            std::wstring p(len, L'\0');
            DragQueryFileW(drop, i, p.data(), len + 1);
            paths.push_back(std::move(p));
        }
    }
    DragFinish(drop);
    if (paths.empty()) {
        return;
    }
    const bool embedMode = doc_.hasCanvas() && ((GetKeyState(VK_CONTROL) & 0x8000) != 0);
    if (embedMode) {
        for (const std::wstring& p : paths) {
            embedImageFile(p);
        }
        return;
    }
    openFileByPath(paths[0]);
}

LRESULT MainWindow::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            dpi_ = DpiHelper::windowDpi(hwnd());
            createControls(instance_);
            DragAcceptFiles(hwnd(), TRUE);
            return 0;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                layoutControls(LOWORD(lParam), HIWORD(lParam));
                if (firstLayout_ && doc_.hasCanvas()) {
                    firstLayout_ = false;
                    canvas_.fitToWindow();
                }
            }
            return 0;
        case WM_DPICHANGED:
            onDpiChanged(HIWORD(wParam), reinterpret_cast<const RECT*>(lParam));
            return 0;
        case WM_TIMER:
            if (wParam == kAutoSaveTimerId) {
                performAutoSave();
            }
            return 0;
        case WM_HOTKEY:
            if (static_cast<int>(wParam) == kCaptureHotKeyId) {
                cmdCaptureScreen();
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = dp(760);
            mmi->ptMinTrackSize.y = dp(520);
            return 0;
        }
        case WM_COMMAND: onCommand(LOWORD(wParam), HIWORD(wParam)); return 0;
        case WM_DROPFILES: onDropFiles(reinterpret_cast<HDROP>(wParam)); return 0;
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            if (confirmDiscardChanges()) {
                clearAutoSave();
                DestroyWindow(hwnd());
            }
            return 0;
        case WM_DESTROY:
            UnregisterHotKey(hwnd(), kCaptureHotKeyId);
            KillTimer(hwnd(), kAutoSaveTimerId);
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return Window::handleMessage(msg, wParam, lParam);
}
