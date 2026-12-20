#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class CliToolsTests : public QObject {
    Q_OBJECT
  private:
    static QString cliPath() {
        return QStringLiteral(CLI_PATH);
    }

    static QJsonObject runCliJson(const QStringList &args, int *exitCode = nullptr) {
        QProcess proc;
        proc.start(cliPath(), args);
        if (!proc.waitForStarted(5000) || !proc.waitForFinished(15000))
            return {};
        if (exitCode)
            *exitCode = proc.exitCode();
        const QByteArray out = proc.readAllStandardOutput().trimmed();
        return QJsonDocument::fromJson(out).object();
    }

  private slots:
    void imageSetLifecycleWorks() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString imgPath = dir.filePath(QStringLiteral("page1.png"));
        QImage img(120, 80, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QVERIFY(img.save(imgPath, "PNG"));

        const QString manifestPath = dir.filePath(QStringLiteral("review.json"));
        int code = -1;
        QJsonObject created = runCliJson({QStringLiteral("image-set"), QStringLiteral("create"),
                                          manifestPath, QStringLiteral("--name"), QStringLiteral("Demo Set")}, &code);
        QCOMPARE(code, 0);
        QVERIFY(created.value(QStringLiteral("ok")).toBool());
        QCOMPARE(created.value(QStringLiteral("name")).toString(), QStringLiteral("Demo Set"));

        QJsonObject upserted = runCliJson({QStringLiteral("image-set"), QStringLiteral("upsert"),
                                           manifestPath, QStringLiteral("--id"), QStringLiteral("home"),
                                           QStringLiteral("--image"), imgPath,
                                           QStringLiteral("--name"), QStringLiteral("Home Page")}, &code);
        QCOMPARE(code, 0);
        QVERIFY(upserted.value(QStringLiteral("ok")).toBool());
        QCOMPARE(upserted.value(QStringLiteral("pages")).toArray().size(), 1);

        QJsonObject listed = runCliJson({QStringLiteral("image-set"), QStringLiteral("list"), manifestPath}, &code);
        QCOMPARE(code, 0);
        QCOMPARE(listed.value(QStringLiteral("pages")).toArray().at(0).toObject().value(QStringLiteral("id")).toString(),
                 QStringLiteral("home"));

        const QString bundlePath = dir.filePath(QStringLiteral("bundled.json"));
        QJsonObject bundled = runCliJson({QStringLiteral("image-set"), QStringLiteral("bundle"),
                                          manifestPath, QStringLiteral("--output"), bundlePath}, &code);
        QCOMPARE(code, 0);
        QVERIFY(bundled.value(QStringLiteral("ok")).toBool());
        QCOMPARE(bundled.value(QStringLiteral("pageCount")).toInt(), 1);
        QVERIFY(QFileInfo::exists(bundlePath));

        QJsonObject removed = runCliJson({QStringLiteral("image-set"), QStringLiteral("remove"),
                                          manifestPath, QStringLiteral("--id"), QStringLiteral("home")}, &code);
        QCOMPARE(code, 0);
        QVERIFY(removed.value(QStringLiteral("pages")).toArray().isEmpty());
    }

    void mcpServerHandshakeAndToolsListWork() {
        QProcess proc;
        proc.start(cliPath(), {QStringLiteral("mcp")});
        QVERIFY(proc.waitForStarted(5000));

        const QByteArray requests =
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}\n"
            "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\",\"params\":{}}\n"
            "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/list\",\"params\":{}}\n"
            "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"unknown/method\",\"params\":{}}\n";
        proc.write(requests);
        proc.closeWriteChannel();
        QVERIFY(proc.waitForFinished(15000));
        QCOMPARE(proc.exitCode(), 0);

        const QList<QByteArray> lines = proc.readAllStandardOutput().trimmed().split('\n');
        QCOMPARE(lines.size(), 4);

        const QJsonObject initResp = QJsonDocument::fromJson(lines.at(0)).object();
        QCOMPARE(initResp.value(QStringLiteral("id")).toInt(), 1);
        QCOMPARE(initResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString(),
                 QStringLiteral("2025-06-18"));

        const QJsonObject pingResp = QJsonDocument::fromJson(lines.at(1)).object();
        QCOMPARE(pingResp.value(QStringLiteral("id")).toInt(), 2);
        QVERIFY(pingResp.contains(QStringLiteral("result")));

        const QJsonObject listResp = QJsonDocument::fromJson(lines.at(2)).object();
        QCOMPARE(listResp.value(QStringLiteral("id")).toInt(), 3);
        const QJsonArray tools = listResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray();
        QCOMPARE(tools.size(), 7);

        const QJsonObject errResp = QJsonDocument::fromJson(lines.at(3)).object();
        QCOMPARE(errResp.value(QStringLiteral("id")).toInt(), 4);
        QCOMPARE(errResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32601);
    }
};

QTEST_MAIN(CliToolsTests)
#include "cli_tools_test.moc"
