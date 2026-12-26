#include "ui/MainWindow.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QPalette>
#include <QStyleHints>
#include <QTimer>
#include <memory>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("AA5SH");
    QApplication::setOrganizationDomain("aa5sh.com");
    QApplication::setApplicationName("shK4-IQ");
    QApplication::setApplicationVersion(APP_VERSION);
#ifndef Q_OS_MACOS
    // Windows 10's own style has no dark version, and leaves white controls.
    QApplication::setStyle("Fusion");
#endif
#ifdef Q_OS_LINUX
    QApplication::setWindowIcon(QIcon(":/shK4-IQ.png"));
    QApplication::setDesktopFileName("com.aa5sh.shk4iq");   // Wayland finds the icon by this
    // Not every desktop there heeds the color scheme below.
    QPalette dark(QColor(0x2d, 0x2d, 0x2d), QColor(0x1e, 0x1e, 0x1e));
    dark.setColor(QPalette::Base, QColor(0x17, 0x17, 0x17));
    dark.setColor(QPalette::AlternateBase, QColor(0x24, 0x24, 0x24));
    dark.setColor(QPalette::Highlight, QColor(0x1f, 0x6f, 0xb5));
    dark.setColor(QPalette::HighlightedText, Qt::white);
    dark.setColor(QPalette::Link, QColor(0x6c, 0xb4, 0xf0));
    dark.setColor(QPalette::PlaceholderText, QColor(0x90, 0x90, 0x90));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        dark.setColor(QPalette::Disabled, role, QColor(0x80, 0x80, 0x80));
    QApplication::setPalette(dark);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif

    // Options for scripted development runs. The password comes from the
    // K4IQ_PASSWORD environment variable so it never shows in the process list.
    QCommandLineParser args;
    args.addHelpOption();
    args.addVersionOption();
    args.addOptions({{"connect", "Connect at startup to <host>.", "host"},
                     {"iq-port", "K4-IQ port.", "port", "10484"},
                     {"cat-port", "CAT port.", "port", "9200"},
                     {"play", "Play a recording instead of connecting.", "file"},
                     {"settings", "Use this settings file instead of the user's.", "file"},
                     {"set", "Preset a saved setting, for example listen=0. Repeatable.", "key=value"},
                     {"grab", "Save a picture of the window to <file>, then quit.", "file"},
                     {"grab-after", "Delay before --grab.", "ms", "8000"}});
    args.process(app);

    for (const QString &pair : args.values("set")) {
        auto s = args.isSet("settings") ? std::make_unique<QSettings>(args.value("settings"), QSettings::IniFormat)
                                        : std::make_unique<QSettings>();
        s->setValue(pair.section('=', 0, 0), pair.section('=', 1));
    }

    MainWindow window(args.value("settings"));
    window.show();
    if (args.isSet("connect"))
        window.connectTo(args.value("connect"), args.value("iq-port").toInt(), args.value("cat-port").toInt(),
                         qEnvironmentVariable("K4IQ_PASSWORD"));
    if (args.isSet("play")) window.playFile(args.value("play"));
    if (args.isSet("grab"))
        QTimer::singleShot(args.value("grab-after").toInt(), &window, [&] {
            const bool ok = window.grab().save(args.value("grab"));
            QApplication::exit(ok ? 0 : 1);
        });
    return app.exec();
}
