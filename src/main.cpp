// QingMo - 应用入口
#include "services/singleinstance.h"
#include "ui/appicons.h"
#include "ui/documenttab.h"
#include "ui/loadingoverlay.h"
#include "ui/mainwindow.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QString>
#include <QTextStream>
#include <QTimer>
#include <QTranslator>

#include <memory>

namespace {

/** 以 UTF-8 编码向流写出文本，避免 Qt5 默认 Latin-1 导致中文双重编码乱码。 */
void writeUtf8(QTextStream& stream, const QString& text)
{
    stream.setCodec("UTF-8");
    stream << text;
    stream.flush();
}

/**
 * 加载 Qt 标准对话框中文翻译（qtbase_zh_CN.qm）。
 * 依次查找便携包 translations/、macOS Resources/translations/ 与 Linux 系统 Qt 翻译目录；
 * 文件不存在时静默跳过，不影响应用启动。
 */
void installStandardDialogTranslations(QApplication& app)
{
    QStringList dirs;
    const QString appDir = QCoreApplication::applicationDirPath();
    dirs << appDir + QStringLiteral("/translations");
    dirs << appDir + QStringLiteral("/../Resources/translations");
    dirs << appDir + QStringLiteral("/../translations");
    dirs << QStringLiteral("/usr/share/qt5/translations");
    dirs << QStringLiteral("/usr/share/qt/translations");
    for (const QString& dir : dirs) {
        if (!QFileInfo::exists(dir)) {
            continue;
        }
        auto* translator = new QTranslator(&app);
        if (translator->load(QStringLiteral("qtbase_zh_CN"), dir)) {
            app.installTranslator(translator);
            return;
        }
        delete translator;
    }
}

} // namespace

int main(int argc, char* argv[])
{
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("QingMo"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QApplication::setOrganizationName(QStringLiteral("QingMo"));
    QApplication::setWindowIcon(qingmo::makeBrandIcon());
    QApplication::setDesktopFileName(QStringLiteral("com.qingmo.editor"));
    installStandardDialogTranslations(app);
#ifdef Q_OS_LINUX
    // 便携包自带 Qt 插件目录；追加系统 Qt5 插件目录，让 fcitx5 等输入法插件也能被找到
    QCoreApplication::addLibraryPath(QStringLiteral("/usr/lib/x86_64-linux-gnu/qt5/plugins"));
    QCoreApplication::addLibraryPath(QStringLiteral("/usr/lib64/qt5/plugins"));
#endif

    QStringList files;
    QString screenshotPath;
    bool smokeTest = false;
    bool endOfOptions = false;
    const QStringList args = app.arguments().mid(1);
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args.at(i);
        if (!endOfOptions) {
            if (a == QLatin1String("--")) {
                endOfOptions = true;
                continue;
            }
            if (a == QLatin1String("--help") || a == QLatin1String("-h")) {
                QTextStream out(stdout);
                writeUtf8(out, QString::fromUtf8(
                    "QingMo 0.1.0 - 轻量跨平台 Markdown 编辑器\n\n"
                    "用法：QingMo [选项] [--] [文件...]\n"
                    "  -V, --version         打印版本信息\n"
                    "  -h, --help            显示本帮助\n"
                    "  --smoke-test          启动后自动退出（供 CI / 冒烟测试）\n"
                    "  --screenshot <png>    打开文件后截图并退出\n"
                    "  --                    其后的参数均视为文件路径\n"));
                return 0;
            }
            if (a == QLatin1String("--version") || a == QLatin1String("-V")) {
                QTextStream out(stdout);
                writeUtf8(out, QStringLiteral("QingMo 0.1.0\nQt %1\n")
                                    .arg(QString::fromLatin1(QT_VERSION_STR)));
                return 0;
            }
            if (a == QLatin1String("--smoke-test")) {
                smokeTest = true;
                continue;
            }
            if (a == QLatin1String("--screenshot") && i + 1 < args.size()) {
                screenshotPath = args.at(++i);
                continue;
            }
            if (a.startsWith(QLatin1String("--screenshot="))) {
                screenshotPath = a.mid(int(sizeof("--screenshot=")) - 1);
                continue;
            }
            if (a.startsWith(QLatin1String("-")) && a.size() > 1) {
                QTextStream err(stderr);
                writeUtf8(err, QStringLiteral("未知选项: %1\n").arg(a));
                return 2;
            }
        }
        files.append(a);
    }

    // 单实例转发：除冒烟/截图等特殊模式外，优先把文件路径转发给已有实例并退出
    const bool specialMode = smokeTest || !screenshotPath.isEmpty();
    qingmo::SingleInstance singleInstance;
    if (!specialMode && singleInstance.notifyPrimary(files)) {
        return 0;
    }

    qingmo::MainWindow window;
    // 没有存活主实例时尝试监听；启动失败（含竞态）则降级为普通启动，不崩溃
    if (!specialMode && singleInstance.startServer()) {
        QObject::connect(&singleInstance, &qingmo::SingleInstance::filesReceived,
                         &window, [&window](const QStringList& forwarded) {
                             window.handleForwardedFiles(forwarded);
                         });
    }
    window.startup(files);
    window.show();

    if (!screenshotPath.isEmpty()) {
        // 等待文件加载/预览渲染/遮罩淡出完成后再截图，避免把加载中画面当成最终界面
        auto* pollTimer = new QTimer(&app);
        pollTimer->setInterval(100);
        auto elapsed = std::make_shared<QElapsedTimer>();
        elapsed->start();
        QObject::connect(pollTimer, &QTimer::timeout, &app,
                         [&window, &app, screenshotPath, pollTimer, elapsed]() {
            bool busy = window.isOpenQueueActive();
            if (!busy) {
                const QList<qingmo::DocumentTab*> tabs = window.findChildren<qingmo::DocumentTab*>();
                for (qingmo::DocumentTab* tab : tabs) {
                    if (!tab || !tab->isVisible()) {
                        continue;
                    }
                    if (tab->isLoading() || tab->isLoadInProgress() || tab->isPreviewRendering()
                        || (tab->loadingOverlay() && tab->loadingOverlay()->isActive())
                        || (tab->previewLoadingOverlay()
                            && tab->previewLoadingOverlay()->isActive())) {
                        busy = true;
                        break;
                    }
                }
            }
            const qint64 elapsedMs = elapsed->elapsed();
            if ((!busy && elapsedMs >= 500) || elapsedMs >= 15000) {
                pollTimer->stop();
                QTimer::singleShot(80, &app, [&window, screenshotPath]() {
                    window.grab().save(screenshotPath);
                    QApplication::quit();
                });
            }
        });
        pollTimer->start();
    } else if (smokeTest) {
        QTimer::singleShot(400, &app, &QCoreApplication::quit);
    }

    return app.exec();
}
