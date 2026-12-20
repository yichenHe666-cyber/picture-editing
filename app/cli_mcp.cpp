#include "cli_commands.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUuid>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

namespace h2d {
namespace {

constexpr auto kServerName = "edithere";
constexpr auto kServerVersion = EDITHERE_VERSION;
constexpr auto kProtocolVersion = "2025-06-18";
constexpr qint64 kMaxFeedbackBytes = 512LL * 1024 * 1024;
constexpr int kMaxInlineImages = 8;

struct CliRunResult {
    int exitCode = -1;
    bool timedOut = false;
    QString stdoutText;
    QString stderrText;
    QString spawnError;
    QJsonObject json;
    bool hasJson = false;
};

struct AnnotateSession {
    QString id;
    QString inputPath;
    QString outputPath;
    bool includeImage = false;
    bool finished = false;
    std::unique_ptr<QProcess> process;
    CliRunResult result;
};

QString resolveCliPath(QString *source, QString *error) {
    const QString explicitPath = qEnvironmentVariable("EDITHERE_CLI");
    if (!explicitPath.isEmpty()) {
        *source = QStringLiteral("EDITHERE_CLI");
        if (QFileInfo::exists(explicitPath) && QFileInfo(explicitPath).isFile())
            return explicitPath;
        *error = QStringLiteral("EDITHERE_CLI 指定的路径不存在或不可执行：%1").arg(explicitPath);
        return explicitPath;
    }
    *source = QStringLiteral("self");
    return QCoreApplication::applicationFilePath();
}

QJsonObject parseLastJsonObject(const QString &stdoutText, bool *ok) {
    *ok = false;
    const QStringList lines = stdoutText.trimmed().split(QRegularExpression(QStringLiteral("\r?\n")), Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines.at(i).trimmed();
        if (!line.startsWith(QLatin1Char('{')))
            continue;
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &err);
        if (err.error == QJsonParseError::NoError && doc.isObject()) {
            *ok = true;
            return doc.object();
        }
    }
    return {};
}

CliRunResult runCliSync(const QString &cliPath, const QStringList &args, int timeoutMs) {
    CliRunResult res;
    QProcess proc;
    proc.start(cliPath, args);
    if (!proc.waitForStarted(5000)) {
        res.spawnError = proc.errorString();
        return res;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        res.timedOut = true;
        proc.kill();
        proc.waitForFinished(1000);
    }
    res.exitCode = proc.exitCode();
    res.stdoutText = QString::fromUtf8(proc.readAllStandardOutput());
    res.stderrText = QString::fromUtf8(proc.readAllStandardError());
    res.json = parseLastJsonObject(res.stdoutText, &res.hasJson);
    return res;
}

QString makeOutputPath(const QString &outputDir, const QString &tag) {
    const QString dir = outputDir.isEmpty()
                            ? QDir(QDir::tempPath()).filePath(QStringLiteral("edithere-feedback"))
                            : QFileInfo(outputDir).absoluteFilePath();
    QDir().mkpath(dir);
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmss"));
    const QString rand = QUuid::createUuid().toString(QUuid::Id128).left(6);
    return QDir(dir).filePath(QStringLiteral("%1-%2-%3.json").arg(tag, stamp, rand));
}

int clampTimeout(const QJsonValue &val) {
    if (!val.isDouble())
        return 1800;
    const int n = qRound(val.toDouble());
    return qBound(1, n, 86400);
}

QJsonObject textBlock(const QString &text) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}};
}

QJsonObject toolResult(const QJsonArray &content, bool isError = false) {
    return QJsonObject{{QStringLiteral("content"), content}, {QStringLiteral("isError"), isError}};
}

QJsonObject cliResultToMcp(const CliRunResult &r, const QString &cliPath) {
    const bool ok = r.exitCode == 0 && !r.timedOut && r.spawnError.isEmpty() &&
                    r.hasJson && r.json.value(QStringLiteral("ok")).toBool();
    const QString body = r.hasJson
                             ? QString::fromUtf8(QJsonDocument(r.json).toJson(QJsonDocument::Indented))
                             : (r.stdoutText.isEmpty() ? r.stderrText : r.stdoutText).trimmed();
    if (ok)
        return toolResult(QJsonArray{textBlock(body)}, false);
    QString msg = QStringLiteral("命令未成功完成。\nedithere-cli 退出码 %1\nCLI: %2").arg(r.exitCode).arg(cliPath);
    if (r.timedOut)
        msg += QStringLiteral("\n连接器等待 CLI 超时，已终止本次进程。");
    if (!r.spawnError.isEmpty())
        msg += QStringLiteral("\n启动错误: ") + r.spawnError;
    if (!body.isEmpty())
        msg += QStringLiteral("\n\n原始输出:\n") + body;
    return toolResult(QJsonArray{textBlock(msg)}, true);
}

QJsonObject loadFeedbackImageBlock(const QJsonValue &imageVal, const QString &jsonPath) {
    if (imageVal.isString()) {
        static const QRegularExpression dataUrlRe(QStringLiteral("^data:(image/(?:png|jpeg|webp|gif|bmp));base64,([A-Za-z0-9+/=]+)$"));
        const auto m = dataUrlRe.match(imageVal.toString());
        if (m.hasMatch())
            return QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                               {QStringLiteral("mimeType"), m.captured(1)},
                               {QStringLiteral("data"), m.captured(2)}};
        return {};
    }
    if (!imageVal.isObject())
        return {};
    const QJsonObject imgObj = imageVal.toObject();
    const QString mode = imgObj.value(QStringLiteral("mode")).toString();
    if (mode == QLatin1String("embedded")) {
        return loadFeedbackImageBlock(imgObj.value(QStringLiteral("dataUrl")), jsonPath);
    }
    if (mode == QLatin1String("file")) {
        const QString fileName = imgObj.value(QStringLiteral("file")).toString();
        if (fileName.isEmpty() || fileName.contains(QLatin1Char('/')) || fileName.contains(QLatin1Char('\\')))
            return {};
        const QString fullPath = QFileInfo(jsonPath).dir().filePath(fileName);
        QFile f(fullPath);
        if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024)
            return {};
        const QString mime = imgObj.value(QStringLiteral("mimeType")).toString(QStringLiteral("image/png"));
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                           {QStringLiteral("mimeType"), mime},
                           {QStringLiteral("data"), QString::fromLatin1(f.readAll().toBase64())}};
    }
    return {};
}

QString summarizeFeedback(const QJsonObject &feedback, const QString &outputPath) {
    const QString version = feedback.value(QStringLiteral("schemaVersion")).toString();
    QStringList lines;
    lines << QStringLiteral("反馈文件: %1").arg(outputPath);
    if (!version.isEmpty())
        lines << QStringLiteral("格式版本: %1").arg(version);
    if (version == QLatin1String("image-set-feedback-1")) {
        const QJsonArray pages = feedback.value(QStringLiteral("pages")).toArray();
        const QJsonArray groupNotes = feedback.value(QStringLiteral("groupNotes")).toArray();
        lines << QStringLiteral("已批注页面数: %1，整组意见数: %2").arg(pages.size()).arg(groupNotes.size());
        for (const auto &entry : pages) {
            const QJsonObject p = entry.toObject();
            const int objCount = p.value(QStringLiteral("feedback")).toObject().value(QStringLiteral("objects")).toArray().size();
            lines << QStringLiteral("- 页面 %1 (%2): %3 条对象").arg(p.value(QStringLiteral("name")).toString(),
                                                                      p.value(QStringLiteral("id")).toString()).arg(objCount);
        }
    } else if (version == QLatin1String("video-feedback-1")) {
        const QJsonArray frames = feedback.value(QStringLiteral("frames")).toArray();
        lines << QStringLiteral("视频批注帧数: %1").arg(frames.size());
    } else {
        const QJsonArray objects = feedback.value(QStringLiteral("objects")).toArray();
        lines << QStringLiteral("标注对象数: %1").arg(objects.size());
        for (int i = 0; i < objects.size(); ++i) {
            const QJsonObject obj = objects.at(i).toObject();
            const QString kind = obj.value(QStringLiteral("kind")).toString(QStringLiteral("object"));
            QStringList noteTexts;
            for (const auto &ann : obj.value(QStringLiteral("annotations")).toArray()) {
                if (ann.isString())
                    noteTexts << ann.toString();
                else if (ann.isObject())
                    noteTexts << ann.toObject().value(QStringLiteral("text")).toString();
            }
            lines << QStringLiteral("%1. [%2] %3").arg(i + 1).arg(kind, noteTexts.join(QStringLiteral("；")));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QJsonObject feedbackResultToMcp(const CliRunResult &r, const QString &outputPath,
                                bool includeImage, const QString &cliPath) {
    const bool ok = r.exitCode == 0 && !r.timedOut && r.spawnError.isEmpty() &&
                    r.hasJson && r.json.value(QStringLiteral("ok")).toBool();
    if (!ok)
        return cliResultToMcp(r, cliPath);
    const QFileInfo fi(outputPath);
    if (!fi.isFile() || fi.size() > kMaxFeedbackBytes) {
        return toolResult(QJsonArray{textBlock(QStringLiteral("反馈文件不可读或超过上限: %1").arg(outputPath))}, true);
    }
    QFile file(outputPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return toolResult(QJsonArray{textBlock(QStringLiteral("无法打开反馈文件: %1").arg(outputPath))}, true);
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return toolResult(QJsonArray{textBlock(QStringLiteral("反馈 JSON 解析失败: %1").arg(err.errorString()))}, true);
    }
    const QJsonObject feedback = doc.object();
    QJsonArray content;
    content.append(textBlock(summarizeFeedback(feedback, outputPath)));
    if (includeImage) {
        const QString version = feedback.value(QStringLiteral("schemaVersion")).toString();
        if (version == QLatin1String("image-set-feedback-1")) {
            int attached = 0;
            for (const auto &entry : feedback.value(QStringLiteral("pages")).toArray()) {
                if (attached >= kMaxInlineImages)
                    break;
                const QJsonObject p = entry.toObject();
                const QJsonObject img = loadFeedbackImageBlock(
                    p.value(QStringLiteral("feedback")).toObject().value(QStringLiteral("image")), outputPath);
                if (!img.isEmpty()) {
                    content.append(textBlock(QStringLiteral("页面 %1 (id=%2)").arg(
                        p.value(QStringLiteral("name")).toString(), p.value(QStringLiteral("id")).toString())));
                    content.append(img);
                    ++attached;
                }
            }
        } else if (version != QLatin1String("video-feedback-1")) {
            const QJsonObject img = loadFeedbackImageBlock(feedback.value(QStringLiteral("image")), outputPath);
            if (!img.isEmpty())
                content.append(img);
        }
    }
    return toolResult(content, false);
}

QJsonObject makeToolDef(const char *name, const char *desc, const QJsonObject &props,
                        const QJsonArray &required = {}) {
    QJsonObject schema{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), props},
    };
    if (!required.isEmpty())
        schema.insert(QStringLiteral("required"), required);
    return QJsonObject{
        {QStringLiteral("name"), QString::fromUtf8(name)},
        {QStringLiteral("description"), QString::fromUtf8(desc)},
        {QStringLiteral("inputSchema"), schema},
    };
}

QJsonArray toolDefinitions() {
    const QJsonObject pathProp{{QStringLiteral("type"), QStringLiteral("string")}};
    const QJsonObject boolProp{{QStringLiteral("type"), QStringLiteral("boolean")}};
    const QJsonObject numProp{{QStringLiteral("type"), QStringLiteral("number")}};
    const QJsonObject annotateProps{
        {QStringLiteral("inputPath"), pathProp},
        {QStringLiteral("outputDir"), pathProp},
        {QStringLiteral("pageContext"), pathProp},
        {QStringLiteral("timeoutSeconds"), numProp},
        {QStringLiteral("includeImage"), boolProp},
        {QStringLiteral("embedImage"), boolProp},
        {QStringLiteral("preview"), boolProp},
    };
    return QJsonArray{
        makeToolDef("edithere_status", "查询 picture-editing 运行与文档状态", QJsonObject{}),
        makeToolDef("edithere_open", "在 picture-editing 中打开图片、视频或项目文件",
                    QJsonObject{{QStringLiteral("inputPath"), pathProp}, {QStringLiteral("pageContext"), pathProp}},
                    QJsonArray{QStringLiteral("inputPath")}),
        makeToolDef("edithere_capture", "唤起 picture-editing 截图标注", QJsonObject{}),
        makeToolDef("edithere_annotate_start", "发起非阻塞标注会话并立即返回 sessionId", annotateProps,
                    QJsonArray{QStringLiteral("inputPath")}),
        makeToolDef("edithere_annotate_poll", "查询标注会话是否完成并返回反馈摘要",
                    QJsonObject{{QStringLiteral("sessionId"), pathProp}},
                    QJsonArray{QStringLiteral("sessionId")}),
        makeToolDef("edithere_annotate", "发起标注会话并等待用户完成返回反馈", annotateProps,
                    QJsonArray{QStringLiteral("inputPath")}),
        makeToolDef("edithere_export", "离线导出已保存项目或图片为反馈 JSON",
                    QJsonObject{{QStringLiteral("inputPath"), pathProp},
                                {QStringLiteral("outputDir"), pathProp},
                                {QStringLiteral("includeImage"), boolProp},
                                {QStringLiteral("embedImage"), boolProp},
                                {QStringLiteral("preview"), boolProp}},
                    QJsonArray{QStringLiteral("inputPath")}),
    };
}

void writeRpc(const QJsonObject &msg) {
    const QByteArray bytes = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
    std::fflush(stdout);
}

void writeReply(const QJsonValue &id, const QJsonObject &result) {
    writeRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("result"), result},
    });
}

void writeError(const QJsonValue &id, int code, const QString &message) {
    writeRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}},
    });
}

QStringList buildAnnotateArgs(const QString &command, const QJsonObject &args, const QString &outputPath, int timeoutSec) {
    QStringList cliArgs{command, args.value(QStringLiteral("inputPath")).toString(),
                        QStringLiteral("--output"), outputPath};
    if (args.value(QStringLiteral("embedImage")).toBool())
        cliArgs << QStringLiteral("--embed-image");
    else if (args.contains(QStringLiteral("includeImage")) && !args.value(QStringLiteral("includeImage")).toBool())
        cliArgs << QStringLiteral("--no-image");
    if (args.value(QStringLiteral("preview")).toBool())
        cliArgs << QStringLiteral("--preview");
    const QString pageContext = args.value(QStringLiteral("pageContext")).toString().trimmed();
    if (!pageContext.isEmpty() && command == QLatin1String("annotate"))
        cliArgs << QStringLiteral("--page-context") << pageContext;
    if (command == QLatin1String("annotate"))
        cliArgs << QStringLiteral("--timeout") << QString::number(timeoutSec);
    return cliArgs;
}

} // namespace

int runMcpServer(const QStringList &args) {
    QString cliSource, cliError;
    const QString cliPath = resolveCliPath(&cliSource, &cliError);

    if (args.contains(QStringLiteral("--help")) || args.contains(QStringLiteral("-h"))) {
        std::printf("picture-editing MCP Server v%s\n"
                    "CLI: %s (%s)\n"
                    "Transport: stdio JSON-RPC 2.0 (protocol %s)\n"
                    "Tools: edithere_status, edithere_open, edithere_capture, edithere_annotate_start, "
                    "edithere_annotate_poll, edithere_annotate, edithere_export\n",
                    kServerVersion, qUtf8Printable(cliPath), qUtf8Printable(cliSource), kProtocolVersion);
        return 0;
    }

    std::fprintf(stderr, "[picture-editing-mcp] CLI: %s (%s)%s\n",
                 qUtf8Printable(cliPath), qUtf8Printable(cliSource),
                 cliError.isEmpty() ? "" : " - unavailable");
    std::fflush(stderr);

    QHash<QString, std::shared_ptr<AnnotateSession>> sessions;
    std::string rawLine;
    while (std::getline(std::cin, rawLine)) {
        const QString line = QString::fromUtf8(rawLine.data(), static_cast<int>(rawLine.size())).trimmed();
        if (line.isEmpty())
            continue;
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            writeError(QJsonValue(QJsonValue::Null), -32700, QStringLiteral("消息不是有效的 JSON。"));
            continue;
        }
        const QJsonObject msg = doc.object();
        const QJsonValue id = msg.value(QStringLiteral("id"));
        const QString method = msg.value(QStringLiteral("method")).toString();
        if (msg.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0") || method.isEmpty()) {
            writeError(id.isUndefined() ? QJsonValue(QJsonValue::Null) : id, -32600,
                       QStringLiteral("消息不是有效的 JSON-RPC 请求。"));
            continue;
        }

        if (method == QLatin1String("notifications/initialized") || method.startsWith(QLatin1String("notifications/")))
            continue;
        if (method == QLatin1String("initialize")) {
            writeReply(id, QJsonObject{
                {QStringLiteral("protocolVersion"), QLatin1String(kProtocolVersion)},
                {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
                {QStringLiteral("serverInfo"), QJsonObject{
                    {QStringLiteral("name"), QLatin1String(kServerName)},
                    {QStringLiteral("version"), QLatin1String(kServerVersion)},
                }},
            });
            continue;
        }
        if (method == QLatin1String("ping")) {
            writeReply(id, QJsonObject{});
            continue;
        }
        if (method == QLatin1String("tools/list")) {
            writeReply(id, QJsonObject{{QStringLiteral("tools"), toolDefinitions()}});
            continue;
        }
        if (method != QLatin1String("tools/call")) {
            if (!id.isUndefined())
                writeError(id, -32601, QStringLiteral("方法不存在: ") + method);
            continue;
        }

        const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
        const QString toolName = params.value(QStringLiteral("name")).toString();
        const QJsonObject toolArgs = params.value(QStringLiteral("arguments")).toObject();

        if (!cliError.isEmpty()) {
            writeReply(id, toolResult(QJsonArray{textBlock(cliError)}, true));
            continue;
        }

        if (toolName == QLatin1String("edithere_status")) {
            writeReply(id, cliResultToMcp(runCliSync(cliPath, {QStringLiteral("status")}, 30000), cliPath));
        } else if (toolName == QLatin1String("edithere_capture")) {
            writeReply(id, cliResultToMcp(runCliSync(cliPath, {QStringLiteral("capture")}, 30000), cliPath));
        } else if (toolName == QLatin1String("edithere_open")) {
            const QString inputPath = toolArgs.value(QStringLiteral("inputPath")).toString();
            if (inputPath.isEmpty()) {
                writeError(id, -32602, QStringLiteral("缺少必需参数: inputPath"));
                continue;
            }
            QStringList cliArgs{QStringLiteral("open"), inputPath};
            const QString pageContext = toolArgs.value(QStringLiteral("pageContext")).toString().trimmed();
            if (!pageContext.isEmpty())
                cliArgs << QStringLiteral("--page-context") << pageContext;
            writeReply(id, cliResultToMcp(runCliSync(cliPath, cliArgs, 30000), cliPath));
        } else if (toolName == QLatin1String("edithere_export")) {
            const QString inputPath = toolArgs.value(QStringLiteral("inputPath")).toString();
            if (inputPath.isEmpty()) {
                writeError(id, -32602, QStringLiteral("缺少必需参数: inputPath"));
                continue;
            }
            const QString outputPath = makeOutputPath(toolArgs.value(QStringLiteral("outputDir")).toString(), QStringLiteral("export"));
            const QStringList cliArgs = buildAnnotateArgs(QStringLiteral("export"), toolArgs, outputPath, 60);
            const bool includeImage = toolArgs.value(QStringLiteral("includeImage")).toBool(false);
            writeReply(id, feedbackResultToMcp(runCliSync(cliPath, cliArgs, 60000), outputPath, includeImage, cliPath));
        } else if (toolName == QLatin1String("edithere_annotate")) {
            const QString inputPath = toolArgs.value(QStringLiteral("inputPath")).toString();
            if (inputPath.isEmpty()) {
                writeError(id, -32602, QStringLiteral("缺少必需参数: inputPath"));
                continue;
            }
            const int timeoutSec = clampTimeout(toolArgs.value(QStringLiteral("timeoutSeconds")));
            const QString outputPath = makeOutputPath(toolArgs.value(QStringLiteral("outputDir")).toString(), QStringLiteral("annotate"));
            const QStringList cliArgs = buildAnnotateArgs(QStringLiteral("annotate"), toolArgs, outputPath, timeoutSec);
            const bool includeImage = toolArgs.value(QStringLiteral("includeImage")).toBool(false);
            writeReply(id, feedbackResultToMcp(runCliSync(cliPath, cliArgs, (timeoutSec + 15) * 1000), outputPath, includeImage, cliPath));
        } else if (toolName == QLatin1String("edithere_annotate_start")) {
            const QString inputPath = toolArgs.value(QStringLiteral("inputPath")).toString();
            if (inputPath.isEmpty()) {
                writeError(id, -32602, QStringLiteral("缺少必需参数: inputPath"));
                continue;
            }
            const int timeoutSec = clampTimeout(toolArgs.value(QStringLiteral("timeoutSeconds")));
            const QString outputPath = makeOutputPath(toolArgs.value(QStringLiteral("outputDir")).toString(), QStringLiteral("annotate"));
            const QStringList cliArgs = buildAnnotateArgs(QStringLiteral("annotate"), toolArgs, outputPath, timeoutSec);
            auto session = std::make_shared<AnnotateSession>();
            session->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            session->inputPath = inputPath;
            session->outputPath = outputPath;
            session->includeImage = toolArgs.value(QStringLiteral("includeImage")).toBool(false);
            session->process = std::make_unique<QProcess>();
            session->process->start(cliPath, cliArgs);
            if (!session->process->waitForStarted(3000)) {
                writeReply(id, toolResult(QJsonArray{textBlock(QStringLiteral("无法启动标注进程: ") + session->process->errorString())}, true));
                continue;
            }
            sessions.insert(session->id, session);
            const QJsonObject body{
                {QStringLiteral("sessionId"), session->id},
                {QStringLiteral("status"), QStringLiteral("running")},
                {QStringLiteral("outputPath"), session->outputPath},
            };
            writeReply(id, toolResult(QJsonArray{textBlock(QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Indented)))}, false));
        } else if (toolName == QLatin1String("edithere_annotate_poll")) {
            const QString sessionId = toolArgs.value(QStringLiteral("sessionId")).toString();
            auto it = sessions.find(sessionId);
            if (it == sessions.end()) {
                writeReply(id, toolResult(QJsonArray{textBlock(QStringLiteral("未找到标注会话: ") + sessionId)}, true));
                continue;
            }
            auto session = it.value();
            if (!session->finished && session->process) {
                if (session->process->state() == QProcess::NotRunning || session->process->waitForFinished(50)) {
                    session->finished = true;
                    session->result.exitCode = session->process->exitCode();
                    session->result.stdoutText = QString::fromUtf8(session->process->readAllStandardOutput());
                    session->result.stderrText = QString::fromUtf8(session->process->readAllStandardError());
                    session->result.json = parseLastJsonObject(session->result.stdoutText, &session->result.hasJson);
                    session->process.reset();
                }
            }
            if (!session->finished) {
                const QJsonObject body{
                    {QStringLiteral("sessionId"), session->id},
                    {QStringLiteral("status"), QStringLiteral("running")},
                };
                writeReply(id, toolResult(QJsonArray{textBlock(QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Indented)))}, false));
            } else {
                const QJsonObject replyObj = feedbackResultToMcp(session->result, session->outputPath,
                                                                 session->includeImage, cliPath);
                sessions.erase(it);
                writeReply(id, replyObj);
            }
        } else {
            writeError(id, -32602, QStringLiteral("未知工具: ") + toolName);
        }
    }

    for (auto &session : sessions) {
        if (session->process && session->process->state() != QProcess::NotRunning) {
            session->process->kill();
            session->process->waitForFinished(1000);
        }
    }
    return 0;
}

} // namespace h2d
