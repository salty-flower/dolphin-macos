// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Thumbnails for the file types Dolphin has no plugin for on macOS (video, PDF,
// Office documents), produced by the system's own Quick Look generator, so the
// bundle needs no third-party codec.

#include <KIO/ThumbnailCreator>
#include <KPluginFactory>

#include <QImage>
#include <QUrl>

#include <memory>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>

namespace
{
// Quick Look answers on its own queue; the thumbnail worker wants the result now.
constexpr int timeoutSeconds = 20;

QImage toQImage(CGImageRef image)
{
    const size_t width = CGImageGetWidth(image);
    const size_t height = CGImageGetHeight(image);
    if (width == 0 || height == 0) {
        return {};
    }

    QImage result(int(width), int(height), QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);

    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(result.bits(),
                                                 width,
                                                 height,
                                                 8,
                                                 size_t(result.bytesPerLine()),
                                                 colorSpace,
                                                 kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host);
    CGColorSpaceRelease(colorSpace);
    if (!context) {
        return {};
    }
    CGContextDrawImage(context, CGRectMake(0, 0, CGFloat(width), CGFloat(height)), image);
    CGContextRelease(context);
    return result;
}
}

class QuickLookThumbnailCreator : public KIO::ThumbnailCreator
{
public:
    QuickLookThumbnailCreator(QObject *parent, const QVariantList &args)
        : KIO::ThumbnailCreator(parent, args)
    {
    }

    KIO::ThumbnailResult create(const KIO::ThumbnailRequest &request) override
    {
        // Quick Look reads files from disk; a remote URL has no local path.
        if (!request.url().isLocalFile()) {
            return KIO::ThumbnailResult::fail();
        }

        const qreal dpr = request.devicePixelRatio() > 0 ? request.devicePixelRatio() : 1.0;
        auto image = std::make_shared<QImage>();

        @autoreleasepool {
            NSURL *url = [NSURL fileURLWithPath:request.url().toLocalFile().toNSString()];
            const CGSize size = CGSizeMake(request.targetSize().width() / dpr, request.targetSize().height() / dpr);

            // Thumbnail only: asking for the icon as well would hand back a generic
            // document icon for every file Quick Look cannot render.
            QLThumbnailGenerationRequest *quickLookRequest =
                [[QLThumbnailGenerationRequest alloc] initWithFileAtURL:url
                                                                   size:size
                                                                  scale:dpr
                                                    representationTypes:QLThumbnailGenerationRequestRepresentationTypeThumbnail];

            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            QLThumbnailGenerator *generator = [QLThumbnailGenerator sharedGenerator];
            [generator generateBestRepresentationForRequest:quickLookRequest
                                          completionHandler:^(QLThumbnailRepresentation *representation, NSError *error) {
                                              if (representation && !error) {
                                                  *image = toQImage(representation.CGImage);
                                              } else if (error && qEnvironmentVariableIsSet("QUICKLOOKTHUMBNAIL_DEBUG")) {
                                                  NSLog(@"quicklookthumbnail: %@ failed: %@", url, error);
                                              }
                                              dispatch_semaphore_signal(done);
                                          }];

            if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, timeoutSeconds * NSEC_PER_SEC)) != 0) {
                [generator cancelRequest:quickLookRequest];
                return KIO::ThumbnailResult::fail();
            }
        }

        return image->isNull() ? KIO::ThumbnailResult::fail() : KIO::ThumbnailResult::pass(*image);
    }
};

K_PLUGIN_CLASS_WITH_JSON(QuickLookThumbnailCreator, "quicklookthumbnail.json")

#include "quicklookthumbnail.moc"
