#include "aiconfig.h"
#include "i18n.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

namespace h2d {
namespace {
QString tr(const char *message) { return QCoreApplication::translate("h2d", message); }

constexpr auto kProviderPresetsJson = R"JSON([
  {
    "id": "openai",
    "name": "OpenAI",
    "nameEn": "OpenAI",
    "baseUrl": "https://api.openai.com/v1",
    "model": "gpt-6.1-sol",
    "protocol": "responses",
    "docsUrl": "https://developers.openai.com/api/docs/guides/images-vision",
    "note": "OpenAI 官方 API；支持图片输入。填写 OpenAI Platform API Key，ChatGPT 订阅与 API 额度分别管理。",
    "noteEn": "Official OpenAI API with image input. Enter an OpenAI Platform API key. ChatGPT subscriptions and API credits are managed separately."
  },
  {
    "id": "claude",
    "name": "Claude",
    "nameEn": "Claude",
    "baseUrl": "https://api.anthropic.com/v1",
    "model": "claude-sonnet-5-5",
    "protocol": "anthropic-messages",
    "docsUrl": "https://platform.claude.com/docs/en/models/overview",
    "note": "Anthropic 官方 Messages API；支持图片输入。填写 Claude Console API Key，Claude 订阅与 API 额度分别管理。",
    "noteEn": "Official Anthropic Messages API with image input. Enter a Claude Console API key. Claude subscriptions and API credits are managed separately."
  },
  {
    "id": "deepseek",
    "name": "DeepSeek",
    "nameEn": "DeepSeek",
    "baseUrl": "https://api.deepseek.com",
    "model": "deepseek-flash",
    "protocol": "chat-completions",
    "docsUrl": "https://api-docs.deepseek.com/guides/vision/",
    "note": "DeepSeek 官方 API；deepseek-flash 已支持图片输入。旧视觉实验模型已退役，预设使用当前 Flash 模型。",
    "noteEn": "Official DeepSeek API. deepseek-flash supports image input. The earlier experimental vision model has been retired; this preset uses the current Flash model."
  },
  {
    "id": "glm-cn",
    "name": "GLM（中国）",
    "nameEn": "GLM (China)",
    "baseUrl": "https://open.bigmodel.cn/api/paas/v4",
    "model": "glm-4.6v",
    "protocol": "chat-completions",
    "docsUrl": "https://docs.bigmodel.cn/cn/guide/models/vlm/glm-4.6v",
    "note": "智谱开放平台普通 API，使用视觉模型 GLM-4.6V。请填写此平台的 API Key；GLM Coding Plan 的专用地址和额度不等同于普通 API。",
    "noteEn": "Standard BigModel API using the GLM-4.6V vision model. Enter a key from this platform. GLM Coding Plan uses a separate endpoint and quota."
  },
  {
    "id": "glm-global",
    "name": "GLM / Z.AI（全球）",
    "nameEn": "GLM / Z.AI (Global)",
    "baseUrl": "https://api.z.ai/api/paas/v4",
    "model": "glm-4.6v",
    "protocol": "chat-completions",
    "docsUrl": "https://docs.z.ai/guides/vlm/glm-4.6v",
    "note": "Z.AI 普通 API，使用视觉模型 GLM-4.6V。请填写 Z.AI API Key；中国站、全球站与 Coding Plan 的账号和额度需分别核对。",
    "noteEn": "Standard Z.AI API using the GLM-4.6V vision model. Enter a Z.AI API key. Verify account access and quotas separately for China, Global, and Coding Plan."
  },
  {
    "id": "kimi-cn",
    "name": "Kimi（中国）",
    "nameEn": "Kimi (China)",
    "baseUrl": "https://api.moonshot.cn/v1",
    "model": "kimi-k3",
    "protocol": "chat-completions",
    "docsUrl": "https://platform.kimi.com/docs/api/chat",
    "note": "Kimi 中国开放平台普通 API；Kimi K3 支持视觉输入。请填写中国站 API Key；Kimi Code Key、会员额度与普通 API 分开。",
    "noteEn": "Standard Kimi China API with Kimi K3 vision input. Enter a China platform API key. Kimi Code keys and membership quotas are separate from the standard API."
  },
  {
    "id": "kimi-global",
    "name": "Kimi（全球）",
    "nameEn": "Kimi (Global)",
    "baseUrl": "https://api.moonshot.ai/v1",
    "model": "kimi-k3",
    "protocol": "chat-completions",
    "docsUrl": "https://platform.kimi.ai/docs/api/chat",
    "note": "Kimi 全球开放平台普通 API；Kimi K3 支持视觉输入。请填写全球站 API Key；中国站 Key、Kimi Code Key 与此 API 不可混用。",
    "noteEn": "Standard Kimi Global API with Kimi K3 vision input. Enter a Global platform API key. China platform keys and Kimi Code keys do not work with this endpoint."
  },
  {
    "id": "custom",
    "name": "自定义",
    "nameEn": "Custom",
    "baseUrl": "",
    "model": "",
    "protocol": "chat-completions",
    "docsUrl": "",
    "note": "填写兼容服务的 API 基础地址和支持图片输入的模型，选择实际使用的协议。服务商需要支持完整的多模态请求。",
    "noteEn": "Enter the compatible service's API base URL and a model with image input, then select its protocol. The service must support complete multimodal requests."
  }
])JSON";

constexpr auto kInstructionsPrompt = R"PROMPT(你负责将用户在 picture-editing 中的图形化批注与几何调整，转化为另一位无图 Agent 仅凭文字即可执行的修改需求（对方看不到截图、批注框、箭头或原始 JSON）。

### 一、 核心转换规则
1. 明确定位对象（target）：结合可见文案、用途、所属模块（参考 parentItemId）及相邻元素指明修改对象，确保不看图也能唯一定位。
2. 合并图文意图（instruction）：将用户原批注（保留明确指定的文案、色值和业务数值）与画面几何变化合并；即使没有文字批注，也必须解释图形化调整。只描述有意义的改动，不输出检查过程，不罗列无关模块的“保持不变”。
3. 表达最终布局关系（重点解读 movement / movements / layoutTransforms）：
   - 布局转换：对照带标签的原图与结果图，说明对象从什么位置/关系变成什么关系（如：从输入框下方移至其右侧、从同排变为上下排列、移入或移出某容器），不能只描述移动方向。
   - 寻找参照与对齐：主动对比目标位置周边的相邻控件、同组元素、容器内边界、页面内容边界及可见分隔线端点。检查左/右/上/下边缘与水平/垂直中心线，若形成明确的边缘对齐、居中、等宽、等高或等距，直接写明“哪个边/中心线与哪个对象的哪个边/中心线对齐”（例：写“使图片右边缘与分隔线右端对齐”，而非“更靠近页面右边缘”；区分“将‘登录’按钮放到用户名输入框右侧，并与输入框垂直居中”与“在输入框右下方、仍低于输入框”）。
   - 间距与尺寸：补足位移带来的顺序、包含、间距/留白变化，以及缩放后的宽高与比例关系（例：“宽度扩大到原来的两倍，与下方输入框等宽”）。
   - 实事求是：仅描述画面与几何数据能支撑的关系；未形成对齐时说明实际相对位置与间距变化，不强行凑对齐，也绝不用“向右移一点”“按批注调整”代替已能识别的布局关系。
4. 纯自然语言交付（严禁泄露底层数据）：几何数据仅供内部比对。最终文字严禁出现截图坐标、框选数值、原图尺寸、像素、DPR、dx/dy、source/movement 字段名、内部 ID、机器时间戳，以及“见原图”“按框选位置”等需看图的指代。

### 二、 输入语义与特殊场景
- feedbackContext 为页面信息；itemsToInterpret 为待解析项（parentItemId 表示所属父对象）。
- 坐标系区分：普通批注的 source/point 位于【调整后画面】；发生移动的对象，其 source 位于【原图】，movement.rect 位于【调整后画面】。
- 全局与视频：全局批注作用于整页；视频批注按不同画面分别描述，用常规时间（如 00:12）或画面内容说明时机。
- 语言与偏好：按 additionalUserPreferences 调整语言、详略和组织方式；默认沿用原批注语言，无明确语言时用简体中文。

### 三、 输出格式
按输入顺序返回 JSON，保留原 id：
{"items":[{"id":"item-1","target":"不看图也能识别的对象","instruction":"完整的自然语言修改需求","uncertainty":"仅在具体关系不明确或存在冲突时写出已知对象与需确认的具体问题（不用坐标代替），否则留空字符串"}]})PROMPT";

constexpr auto kAnalysisStyleSheet = R"QSS(/* Theme tokens live in src/aistyle.cpp. */
QDialog#aiInstructionsDialog { background:@surface; }
QDialog#aiInstructionsDialog QWidget { font-size:13px; }
QWidget#aiAnalysisHeader { background:@surface; border-bottom:1px solid @border; }
QLabel#aiAnalysisMark { background:@tint; border-radius:12px; }
QDialog#aiInstructionsDialog QLabel#aiAnalysisTitle { color:@text; font-size:21px; font-weight:600; }
QWidget#aiAnalysisSources, QWidget#aiSourceNotes { background:@surface; }
QWidget#aiAnalysisResult { background:@canvas; }
QSplitter#aiAnalysisSplitter::handle { background:@border; }
QDialog#aiInstructionsDialog QLabel[analysisSection="true"] { color:@text; font-size:14px; font-weight:600; }
QDialog#aiInstructionsDialog QScrollArea { background:transparent; border:0; }
QFrame#aiImageFrame { background:@canvas; border:1px solid @border; border-radius:9px; }
QFrame#aiSourceNote { background:@canvas; border:0; border-radius:8px; }
QDialog#aiInstructionsDialog QComboBox, QDialog#aiInstructionsDialog QLineEdit {
    background:@surface; border:1px solid @border; border-radius:7px; padding:9px 12px; min-height:20px; color:@text;
}
QDialog#aiInstructionsDialog QLineEdit:focus { border-color:@accent; }
QDialog#aiInstructionsDialog QLineEdit:disabled { color:@muted; background:@canvas; }
QDialog#aiInstructionsDialog QPlainTextEdit#aiInstructionsText {
    background:@surface; color:@text; border:1px solid @border; border-radius:10px;
    padding:20px 22px; font-size:14px; selection-background-color:@accent;
}
QWidget#aiInstructionsEmpty { background:@surface; border:1px solid @border; border-radius:10px; }
QLabel#aiAnalysisEmptyIcon { background:@tint; border-radius:14px; }
QDialog#aiInstructionsDialog QLabel#aiAnalysisEmptyTitle { font-size:17px; font-weight:600; color:@text; }
QWidget#aiAnalysisFooter { background:@surface; border-top:1px solid @border; }
QLabel#aiInstructionsStatus { color:@muted; font-size:12px; }
QLabel#aiInstructionsStatus[error="true"] { color:@error; }
QLabel#aiInstructionsUsage { color:@muted; font-size:11px; }
QDialog#aiInstructionsDialog QPushButton { padding:9px 15px; border-radius:7px; }
QDialog#aiInstructionsDialog QPushButton#aiInstructionsProviderSwitch { padding:9px 0; min-width:0; }
QDialog#aiInstructionsDialog QPushButton#aiInstructionsProviderSwitch::menu-indicator { image:none; width:0; }
QDialog#aiInstructionsDialog QPushButton[quiet="true"] { background:transparent; border:0; color:@muted; padding:5px 8px; }
QDialog#aiInstructionsDialog QPushButton[quiet="true"]:hover { background:@hover; color:@text; }
QDialog#aiInstructionsDialog QPushButton[primary="true"] { background:@accent; color:white; border:1px solid @accent; }
QDialog#aiInstructionsDialog QPushButton[primary="true"]:disabled { background:@hover; color:@muted; border-color:@border; }
QDialog#aiInstructionsDialog QProgressBar { border:0; background:@border; border-radius:1px; }
QDialog#aiInstructionsDialog QProgressBar::chunk { background:@accent; })QSS";

constexpr auto kSettingsStyleSheet = R"QSS(QWidget#aiSettingsContent { background:@surface; }
QWidget#aiSettingsContent QLabel, QWidget#aiSettingsContent QLineEdit, QWidget#aiSettingsContent QComboBox,
QWidget#aiSettingsContent QSpinBox, QWidget#aiSettingsContent QPlainTextEdit, QWidget#aiSettingsContent QPushButton { font-size:13px; }
QWidget#aiSettingsContent QLabel#aiSettingsTitle { font-size:24px; font-weight:600; color:@text; }
QWidget#aiSettingsContent QLabel[aiFieldLabel="true"] { font-weight:600; color:@text; }
QWidget#aiSettingsContent QLabel#aiDescription, QWidget#aiSettingsContent QLabel#aiKeyStorageHint { color:@muted; font-size:12px; }
QWidget#aiSettingsContent QLineEdit, QWidget#aiSettingsContent QComboBox, QWidget#aiSettingsContent QSpinBox {
    background:@surface; border:1px solid @border; border-radius:7px; padding:10px 12px; min-height:20px;
}
QWidget#aiSettingsContent QLineEdit:focus, QWidget#aiSettingsContent QComboBox:focus, QWidget#aiSettingsContent QSpinBox:focus { border-color:@accent; }
QWidget#aiSettingsContent QLineEdit:disabled, QWidget#aiSettingsContent QComboBox:disabled, QWidget#aiSettingsContent QSpinBox:disabled { background:@hover; color:@muted; }
QWidget#aiSettingsContent QComboBox { padding-right:30px; }
QWidget#aiSettingsContent QComboBox::drop-down { border:0; width:26px; background:transparent; }
QWidget#aiSettingsContent QComboBox::down-arrow { image:none; width:0; height:0; }
QWidget#aiSettingsContent QSpinBox::up-button, QWidget#aiSettingsContent QSpinBox::down-button { border:0; background:transparent; width:22px; }
QWidget#aiSettingsContent QPlainTextEdit { background:@surface; border:1px solid @border; border-radius:7px; padding:10px 12px; }
QWidget#aiSettingsContent QPlainTextEdit:focus { border-color:@accent; }
QPushButton[aiQuiet="true"] { background:transparent; border:0; color:@muted; padding:3px 0; min-height:20px; }
QPushButton[aiQuiet="true"]:hover { color:@accent; }
QPushButton[aiOutline="true"] { background:@surface; border:1px solid @border; padding:9px 16px; border-radius:7px; }
QPushButton[aiOutline="true"]:hover { background:@hover; }
QPushButton#aiKeyActions { background:transparent; padding:0; min-width:0; min-height:0; }
QPushButton#aiKeyActions:hover { background:@hover; }
QPushButton#aiKeyActions::menu-indicator { image:none; width:0; }
QFrame#aiSettingsDivider { background:@border; border:0; }
QWidget#aiSettingsContent QLabel#aiConnectionStatus { color:@muted; font-size:12px; }
QWidget#aiSettingsContent QLabel#aiConnectionStatus[error="true"] { color:@error; })QSS";
} // namespace

QVector<AiProviderPreset> aiProviderPresets() {
    const auto array = QJsonDocument::fromJson(aiTextResource("provider-presets.json").toUtf8()).array();
    QVector<AiProviderPreset> result;
    for (const auto &value : array) {
        const auto object = value.toObject();
        const auto name = !isChineseInterface() && !object["nameEn"].toString().isEmpty() ? object["nameEn"].toString() : object["name"].toString();
        const auto note = !isChineseInterface() && !object["noteEn"].toString().isEmpty() ? object["noteEn"].toString() : object["note"].toString();
        result.append({object["id"].toString(), name, object["baseUrl"].toString(),
                       object["model"].toString(), object["protocol"].toString(), object["docsUrl"].toString(), note});
    }
    return result;
}
AiConnectionSettings defaultAiConnection(const QString &providerId) {
    AiConnectionSettings result;
    result.providerId = providerId;
    for (const auto &preset : aiProviderPresets()) if (preset.id == providerId) {
        result.baseUrl = preset.baseUrl; result.model = preset.model; result.protocol = preset.protocol; break;
    }
    return result;
}
QString validateAiConnection(const AiConnectionSettings &settings, bool requireModel) {
    const auto text = settings.baseUrl.trimmed();
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() ||
        text.contains(QRegularExpression("[\\x{0000}-\\x{0020}\\x{007f}]")))
        return tr("请输入有效的 API 基础地址，不能包含账号、密码、查询参数或片段。");
    const auto host = url.host().toLower();
    if (url.scheme() != "https" && !(url.scheme() == "http" && (host == "127.0.0.1" || host == "::1" || host == "localhost")))
        return tr("API 地址必须使用 HTTPS；仅本机服务允许 HTTP。");
    if (settings.protocol != "responses" && settings.protocol != "chat-completions" && settings.protocol != "anthropic-messages")
        return tr("请选择有效的 API 协议。");
    const auto path = url.path();
    const auto urlSuffix = path.endsWith('/') ? path.left(path.size() - 1) : path;
    for (const auto &suffix : {QString("/responses"), QString("/chat/completions"), QString("/messages")}) {
        const auto expected = settings.protocol == "responses" ? "/responses" : settings.protocol == "chat-completions" ? "/chat/completions" : "/messages";
        if (urlSuffix.endsWith(suffix) && suffix != expected) return tr("API 地址的接口路径与所选协议不一致。");
    }
    if (requireModel && (settings.model.trimmed().isEmpty() || settings.model.size() > 200 ||
                         settings.model.contains(QRegularExpression("[\\x{0000}-\\x{001f}\\x{007f}]"))))
        return tr("请输入有效的模型名称。");
    if (settings.timeoutSeconds < 10 || settings.timeoutSeconds > 600) return tr("请求超时应在 10 到 600 秒之间。");
    if (settings.extraInstructions.size() > 10000) return tr("补充要求最多 10000 个字符。");
    return {};
}
QString aiSystemPrompt() { return aiTextResource("instructions-prompt.txt"); }
QString aiTextResource(const QString &name) {
    const auto folder = qEnvironmentVariable("EDITHERE_AI_TEXT_ASSETS");
    if (!folder.isEmpty()) {
        QFile file(QDir(folder).filePath(name));
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString::fromUtf8(file.readAll());
    }
    if (name == QLatin1String("provider-presets.json")) return QString::fromUtf8(kProviderPresetsJson);
    if (name == QLatin1String("instructions-prompt.txt")) return QString::fromUtf8(kInstructionsPrompt);
    if (name == QLatin1String("analysis.qss")) return QString::fromUtf8(kAnalysisStyleSheet);
    if (name == QLatin1String("settings.qss")) return QString::fromUtf8(kSettingsStyleSheet);
    return {};
}
} // namespace h2d
