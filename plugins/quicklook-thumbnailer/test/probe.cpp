// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Loads the plugin from a directory and runs it on one file, so the thumbnail
// path can be checked without starting Dolphin.
//   quicklook-probe <plugin.so> <file> <mime type> <out.png> [size]

#include <KIO/ThumbnailCreator>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QSize>
#include <QTextStream>
#include <QUrl>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);
    if (argc < 5) {
        out << "usage: quicklook-probe <plugin.so> <file> <mime type> <out.png> [size]\n";
        return 2;
    }
    const int size = argc > 5 ? QString::fromLocal8Bit(argv[5]).toInt() : 256;

    const KPluginMetaData metaData(QString::fromLocal8Bit(argv[1]));
    if (!metaData.isValid()) {
        out << "plugin metadata invalid: " << QString::fromLocal8Bit(argv[1]) << "\n";
        return 1;
    }
    out << "mime types: " << metaData.mimeTypes().join(QLatin1String(", ")) << "\n";

    const auto result = KPluginFactory::instantiatePlugin<KIO::ThumbnailCreator>(metaData);
    if (!result) {
        out << "load failed: " << result.errorString << "\n";
        return 1;
    }

    QElapsedTimer timer;
    timer.start();
    const KIO::ThumbnailRequest request(QUrl::fromLocalFile(QString::fromLocal8Bit(argv[2])),
                                        QSize(size, size),
                                        QString::fromLocal8Bit(argv[3]),
                                        1.0,
                                        0.0F);
    const KIO::ThumbnailResult thumbnail = result.plugin->create(request);
    out << "valid=" << thumbnail.isValid() << " in " << timer.elapsed() << " ms\n";
    if (!thumbnail.isValid()) {
        return 1;
    }
    out << "image " << thumbnail.image().width() << "x" << thumbnail.image().height() << "\n";
    return thumbnail.image().save(QString::fromLocal8Bit(argv[4])) ? 0 : 1;
}
