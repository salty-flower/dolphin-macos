// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Asks KIO for a preview the way Dolphin does: through PreviewJob and the
// "thumbnail" KIO worker, which loads the plugin from QT_PLUGIN_PATH in its own
// process. This is what proves the plugin is found and runs outside a GUI app.
//   preview-probe <file> <mime type> <out.png> [size]

#include <KFileItem>
#include <KIO/PreviewJob>

#include <QGuiApplication>
#include <QPixmap>
#include <QSize>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <sys/stat.h>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);
    if (argc < 4) {
        out << "usage: preview-probe <file> <mime type> <out.png> [size]\n";
        return 2;
    }
    const int size = argc > 4 ? QString::fromLocal8Bit(argv[4]).toInt() : 256;
    const QString outPath = QString::fromLocal8Bit(argv[3]);

    const KFileItem item(QUrl::fromLocalFile(QString::fromLocal8Bit(argv[1])), QString::fromLocal8Bit(argv[2]), S_IFREG);
    const QStringList enabled{QStringLiteral("quicklookthumbnail")};

    int exitCode = 1;
    KIO::PreviewJob *job = KIO::filePreview(KFileItemList{item}, QSize(size, size), &enabled);
    job->setIgnoreMaximumSize(true);
    QObject::connect(job, &KIO::PreviewJob::gotPreview, &app, [&](const KFileItem &, const QPixmap &pixmap) {
        out << "preview " << pixmap.width() << "x" << pixmap.height() << "\n";
        exitCode = pixmap.save(outPath) ? 0 : 1;
    });
    QObject::connect(job, &KIO::PreviewJob::failed, &app, [&](const KFileItem &) {
        out << "preview failed\n";
    });
    QObject::connect(job, &KJob::result, &app, [&]() {
        app.quit();
    });
    QTimer::singleShot(30000, &app, [&]() {
        out << "timeout\n";
        app.quit();
    });

    app.exec();
    return exitCode;
}
