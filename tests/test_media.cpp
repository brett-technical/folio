#include "test_helpers.h"

#include <QClipboard>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMimeDatabase>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QThread>

#include <sys/stat.h>

#include "previewer.h"

class MediaTests : public FolioTestBase {
    Q_OBJECT

private slots:
    void thumbnailsFollowTheFreedesktopCache()
    {
        QTemporaryDir dir;
        QImage picture(800, 400, QImage::Format_RGB32);
        picture.fill(Qt::red);
        const QString file = dir.filePath("wide.png");
        QVERIFY(picture.save(file));

        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QVERIFY(thumbnails.cached(file).isNull());
        QVERIFY(!QFile::exists(dir.filePath("cache")));
        const QImage thumb = thumbnails.load(file, "image/png", 256);
        QCOMPARE(thumb.size(), QSize(256, 128));

        // Cached under the spec's name, tagged so other apps trust it.
        const QString cached = dir.filePath("cache/large/" + Thumbnails::cacheKey(file));
        QVERIFY(QFile::exists(cached));
        const QImage stored(cached);
        QCOMPARE(stored.text("Thumb::URI"), QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded));
        QVERIFY(!stored.text("Thumb::MTime").isEmpty());

        // A fresh cache entry is served as is: overwrite it with a marker
        // color and the next load must return the cached pixels.
        QImage marked = stored;
        marked.fill(Qt::blue);
        QVERIFY(marked.save(cached));
        QCOMPARE(thumbnails.cached(file).pixelColor(0, 0), QColor(Qt::blue));
        QCOMPARE(thumbnails.load(file, "image/png", 256).pixelColor(0, 0), QColor(Qt::blue));
        QCOMPARE(Thumbnails::bucketFor(128), QString("normal"));
        QCOMPARE(Thumbnails::bucketFor(512), QString("x-large"));
    }

    // The details' sharp pictures: a large one is made once at the size
    // asked for and kept, then read back from Folio's own cache until it
    // changes; a small one is read as it is.
    void thumbnailsKeepSharpPictures()
    {
        QTemporaryDir dir;
        const QString big = dir.filePath("big.png"), small = dir.filePath("small.png");
        QImage picture(3000, 2000, QImage::Format_RGB32);
        picture.fill(Qt::darkCyan);
        QVERIFY(picture.save(big));
        QVERIFY(picture.scaled(400, 300).save(small));
        Thumbnails thumbnails(dir.filePath("cache/thumbnails"), {dir.filePath("none")});

        bool fresh = false;
        QDateTime read;
        QImage image = thumbnails.sharp(big, "image/png", 1024, &fresh, &read);
        QVERIFY(fresh);
        QCOMPARE(image.size(), QSize(1024, 682));
        QCOMPARE(read, QFileInfo(big).lastModified());
        thumbnails.keep(image, big, 1024, read);
        const QString kept = dir.filePath("cache/folio/sharp/1024/") + Thumbnails::cacheKey(big).chopped(4) + ".jpg";
        QVERIFY2(QFileInfo::exists(kept), qPrintable(kept));
        // Only its owner may read it, and the folders it's in.
        QCOMPARE(QFileInfo(kept).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFileDevice::Permissions());
        QCOMPARE(QFileInfo(QFileInfo(kept).absolutePath()).permissions() & (QFile::ReadOther | QFile::ExeOther), QFileDevice::Permissions());
        // Kept under the time it was read at, not the file's time now: one
        // saved over while it was read is made again.
        QCOMPARE(QFileInfo(kept).lastModified(), read);
        image = thumbnails.sharp(big, "image/png", 1024, &fresh, &read);
        QVERIFY(!fresh);
        QCOMPARE(image.size(), QSize(1024, 682));

        // Changed, it's made again.
        {
            QFile file(big);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(60), QFileDevice::FileModificationTime));
        }
        thumbnails.sharp(big, "image/png", 1024, &fresh, &read);
        QVERIFY(fresh);

        image = thumbnails.sharp(small, "image/png", 1024, &fresh, &read);
        QVERIFY(!fresh);
        QCOMPARE(image.size(), QSize(400, 300));
    }

    void thumbnailsFollowAPictureSavedOver()
    {
        // Qt keeps the images it has shown by their URL, and a re-read makes
        // new tiles that ask again, so a picture saved over must ask with a
        // URL of its own, and the cache must make it anew.
        QTemporaryDir dir;
        const QString file = dir.filePath("photo.png");
        QVERIFY(QImage(64, 32, QImage::Format_RGB32).save(file));
        const QDateTime then = QFileInfo(file).lastModified();

        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent tile(&engine);
        tile.setData("import QtQuick\nimport \"Format.js\" as Format\n"
                     "Image { required property string path; required property var modified\n"
                     "        asynchronous: true; source: Format.thumb(path, \"image/png\", 128, modified) }",
                     QUrl::fromLocalFile(QFINDTESTDATA("../src/Format.js")));
        auto shownWidth = [&](const QDateTime &modified) {
            std::unique_ptr<QObject> image(tile.createWithInitialProperties({{"path", file}, {"modified", modified}}));
            const bool shown = image && QTest::qWaitFor([&] { return image->property("implicitWidth").toInt() > 0; }, 5000);
            return shown ? image->property("implicitWidth").toInt() : -1;
        };
        QCOMPARE(shownWidth(then), 64);

        // Saved over twice within one second, as an editor's quick saves
        // can be: the spec's whole seconds can't tell them apart.
        const QDateTime second = QDateTime::fromSecsSinceEpoch(then.toSecsSinceEpoch() + 60);
        auto saveAt = [&](const QSize &size, const QDateTime &when) {
            QVERIFY(QImage(size, QImage::Format_RGB32).save(file));
            QFile saved(file);
            QVERIFY(saved.open(QIODevice::ReadWrite));
            QVERIFY(saved.setFileTime(when, QFileDevice::FileModificationTime));
        };
        saveAt({32, 64}, second.addMSecs(100));
        QCOMPARE(shownWidth(second.addMSecs(100)), 32);
        saveAt({64, 32}, second.addMSecs(600));
        QCOMPARE(shownWidth(second.addMSecs(600)), 64);
    }

    void thumbnailsReadInstalledThumbnailers()
    {
        QTemporaryDir dir;
        write(dir.filePath("demo.thumbnailer"),
              "[Thumbnailer Entry]\nTryExec=/bin/sh\nExec=/bin/sh -c \"exit 1\" %i %o %s\nMimeType=video/mp4;video/webm;\n");
        // One left behind by a program since removed is no thumbnailer.
        write(dir.filePath("gone.thumbnailer"),
              "[Thumbnailer Entry]\nExec=" + dir.filePath("no-such-program").toUtf8() + " %i %o\nMimeType=video/ogg;\n");
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()});
        QVERIFY(thumbnails.thumbnailerFor("video/webm").startsWith("/bin/sh"));
        QVERIFY(thumbnails.thumbnailerFor("video/ogg").isEmpty());

        // A thumbnailer that fails leaves a failure marker, so it isn't retried.
        write(dir.filePath("clip.mp4"), "not a video");
        QVERIFY(thumbnails.load(dir.filePath("clip.mp4"), "video/mp4", 128).isNull());
        QVERIFY(QFile::exists(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(dir.filePath("clip.mp4")))));
    }

    void thumbnailsStopAThumbnailerWithWhatItStarted()
    {
        QTemporaryDir dir;
        // The thumbnailer starts a helper of its own, notes the helper's number beside itself, and never ends.
        const QString script = dir.filePath("hang.sh"), clip = dir.filePath("clip.mp4");
        write(script, "sleep 300 &\necho $! > \"$0.helper\"\nwait\n");
        write(dir.filePath("demo.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/sh \"" + script.toUtf8() + "\" %i %o\nMimeType=video/mp4;\n");
        write(clip, "not a video");
        const Thumbnails thumbnails(dir.filePath("cache"), {dir.path()}, {}, 1000);
        QVERIFY(thumbnails.load(clip, "video/mp4", 128).isNull());

        // Past its time the helper is stopped as well.
        QFile noted(script + ".helper");
        QVERIFY(noted.open(QIODevice::ReadOnly));
        const QString helper = QString::fromLatin1(noted.readAll()).trimmed();
        QVERIFY(helper.toInt() > 0);
        QTRY_VERIFY(ended(helper.toInt()));
        // A file its thumbnailer hangs on is held back like any other it fails on.
        QVERIFY(QFile::exists(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(clip))));
    }

    void thumbnailsHandAThumbnailerANameThatHoldsACode()
    {
        QTemporaryDir dir;
        // The thumbnailer copies its input out and notes the third argument it was given beside itself.
        const QString script = dir.filePath("copy.sh");
        write(script, "cp \"$1\" \"$2\" && printf %s \"$3\" > \"$0.said\"\n");
        write(dir.filePath("demo.thumbnailer"), "[Thumbnailer Entry]\nExec=/bin/sh \"" + script.toUtf8()
              + "\" %i %o \"--size=%s,%s 100%% %u\"\nMimeType=video/mp4;\n");
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()});

        // A name with every code in it is still one file to the thumbnailer, by path and by URI.
        const QString clip = dir.filePath("50%off %sale %up %in 100%%.mp4");
        QVERIFY(QImage(10, 20, QImage::Format_RGB32).save(clip, "PNG"));
        QCOMPARE(thumbnails.load(clip, "video/mp4", 128).size(), QSize(10, 20));
        QFile said(script + ".said");
        QVERIFY(said.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(said.readAll()),
                 "--size=128,128 100% " + QUrl::fromLocalFile(clip).toString(QUrl::FullyEncoded));
    }

    void thumbnailsRememberOnlyWhatFailed()
    {
        QTemporaryDir dir;
        QImage frame(64, 32, QImage::Format_RGB32);
        frame.fill(Qt::green);
        QVERIFY(frame.save(dir.filePath("frame.png")));
        write(dir.filePath("heif.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/cp \"" + dir.filePath("frame.png").toUtf8() + "\" %o\nMimeType=image/heif;\n");
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()});

        // Nothing could make one, so nothing failed: a thumbnailer installed
        // later still gets its turn.
        write(dir.filePath("bundle.zip"), "not a zip");
        QVERIFY(thumbnails.load(dir.filePath("bundle.zip"), "application/zip", 128).isNull());
        QVERIFY(!QFile::exists(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(dir.filePath("bundle.zip")))));

        // A folder's peek asks for any picture, and gets the thumbnailer for
        // the one it names.
        write(dir.filePath("photo.heic"), "not a real heic");
        QCOMPARE(thumbnails.load(dir.filePath("photo.heic"), "image/*", 128).size(), QSize(64, 32));

        // What failed is remembered with the round it failed in, and one
        // remembered from before a fix (files on other machines) is tried
        // again.
        write(dir.filePath("broken.thumbnailer"), "[Thumbnailer Entry]\nExec=/bin/false %o\nMimeType=image/x-broken;\n");
        Thumbnails withBroken(dir.filePath("cache"), {dir.path()});
        write(dir.filePath("never.broken"), "x");
        QVERIFY(withBroken.load(dir.filePath("never.broken"), "image/x-broken", 128).isNull());
        const QImage marker(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(dir.filePath("never.broken"))));
        QCOMPARE(marker.text("X-Folio::Round"), QString("3"));
        // A marker from round 2, for a picture that can be made.
        const QFileInfo picture(dir.filePath("frame.png"));
        QImage old(1, 1, QImage::Format_ARGB32);
        old.setText("Thumb::MTime", QString::number(picture.lastModified().toSecsSinceEpoch()));
        old.setText("X-Folio::MTime", QString::number(picture.lastModified().toMSecsSinceEpoch()));
        old.setText("X-Folio::Round", "2");
        QVERIFY(old.save(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(picture.filePath()))));
        QVERIFY(!withBroken.load(picture.filePath(), "image/png", 128).isNull());
    }

    // A file on another machine goes to a thumbnailer given a URI by a link
    // to it, a file:// one with its extension: GIO would turn the mount's
    // own path back into sftp://, which most thumbnailers can't open. The
    // thumbnail is still kept under the file's own path.
    void thumbnailsReachOtherMachinesByALink()
    {
        QTemporaryDir dir;
        QImage frame(64, 32, QImage::Format_RGB32);
        frame.fill(Qt::green);
        QVERIFY(frame.save(dir.filePath("frame.png")));
        // Says what it was given, and makes the frame its thumbnail.
        write(dir.filePath("record"), "#!/bin/sh\necho \"$1\" > \"" + dir.filePath("given").toUtf8()
              + "\"\ncp \"" + dir.filePath("frame.png").toUtf8() + "\" \"$2\"\n");
        QVERIFY(QFile::setPermissions(dir.filePath("record"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        write(dir.filePath("record.thumbnailer"),
              "[Thumbnailer Entry]\nExec=" + dir.filePath("record").toUtf8() + " %u %o\nMimeType=application/pdf;\n");
        QDir(dir.path()).mkpath("gvfs/sftp:host=far/home");
        const QString remote = dir.filePath("gvfs/sftp:host=far/home/Order 42.pdf");
        write(remote, "%PDF");
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()}, dir.filePath("gvfs"));

        QVERIFY(!thumbnails.load(remote, "application/pdf", 128).isNull());
        QFile given(dir.filePath("given"));
        QVERIFY(given.open(QIODevice::ReadOnly));
        const QUrl url(QString::fromUtf8(given.readAll()).trimmed());
        QCOMPARE(url.scheme(), QString("file"));
        QVERIFY2(!url.toLocalFile().startsWith(dir.filePath("gvfs")), qPrintable(url.toString()));
        QCOMPARE(QFileInfo(url.toLocalFile()).fileName(), QString("input.pdf"));
        QVERIFY(QFile::exists(dir.filePath("cache/normal/" + Thumbnails::cacheKey(remote))));

        // A file here goes as it is.
        const QString local = dir.filePath("Order 43.pdf");
        write(local, "%PDF");
        QVERIFY(!thumbnails.load(local, "application/pdf", 128).isNull());
        given.close();
        QVERIFY(given.open(QIODevice::ReadOnly));
        QCOMPARE(QUrl(QString::fromUtf8(given.readAll()).trimmed()).toLocalFile(), local);
    }

    void thumbnailsSetTextOnAPage()
    {
        QTemporaryDir dir;
        write(dir.filePath("notes.md"), "# Packing\n\n- passport\n- charger\n");
        const QImage page = Thumbnails::textPage(dir.filePath("notes.md"), 256, QColor("#fafaf7"), QColor("#303034"));
        QCOMPARE(page.size(), QSize(218, 256));
        // Dark ink near the top left, where the first line is; plain paper
        // at the bottom right.
        bool ink = false;
        for (int y = 0; y < 40 && !ink; ++y)
            for (int x = 0; x < 120 && !ink; ++x)
                ink = qGray(page.pixel(x, y)) < 128;
        QVERIFY(ink);
        QVERIFY(qGray(page.pixel(214, 252)) > 240);

        // A FIFO named like text is never opened: reading it would block.
        const QString fifo = dir.filePath("events.txt");
        QCOMPARE(mkfifo(QFile::encodeName(fifo).constData(), 0600), 0);
        QVERIFY(Thumbnails::textPage(fifo, 256, Qt::white, Qt::black).isNull());

        // Binary that claims to be text gets the stand-in.
        write(dir.filePath("blob.txt"), QByteArray("abc\0def", 7));
        QVERIFY(Thumbnails::textPage(dir.filePath("blob.txt"), 256, Qt::white, Qt::black).isNull());
    }

    void thumbnailsDrawAPdfsFirstPage()
    {
        if (QStandardPaths::findExecutable("pdftoppm").isEmpty())
            QSKIP("pdftoppm (Poppler) isn't installed");
        QTemporaryDir dir;
        {
            QPdfWriter pdf(dir.filePath("itinerary.pdf"));
            pdf.setPageSize(QPageSize(QPageSize::A4));
            QPainter painter(&pdf);
            painter.fillRect(QRect(0, 0, 2000, 2000), Qt::black);
        }
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()});
        const QImage page = thumbnails.load(dir.filePath("itinerary.pdf"), "application/pdf", 256);
        QCOMPARE(page.height(), 256);
        QVERIFY(page.width() > 150 && page.width() < 200);
        QVERIFY(qGray(page.pixel(5, 5)) < 64);
        QVERIFY(qGray(page.pixel(page.width() - 3, page.height() - 3)) > 200);
    }

    void thumbnailsKeepSmallRastersNativeAndRenderSvgsSharp()
    {
        QTemporaryDir dir;
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});

        // A small raster PNG must not be upscaled past its native dimensions.
        QImage small(32, 16, QImage::Format_RGB32);
        small.fill(Qt::green);
        const QString smallPng = dir.filePath("small.png");
        QVERIFY(small.save(smallPng));
        const QImage smallThumb = thumbnails.load(smallPng, "image/png", 256);
        QCOMPARE(smallThumb.size(), QSize(32, 16));
        QCOMPARE(smallThumb.pixelColor(0, 0), QColor(Qt::green));

        // A large raster PNG is still downscaled to fit the target bucket.
        QImage large(400, 200, QImage::Format_RGB32);
        large.fill(Qt::blue);
        const QString largePng = dir.filePath("large.png");
        QVERIFY(large.save(largePng));
        QCOMPARE(thumbnails.load(largePng, "image/png", 128).size(), QSize(128, 64));

        // A small vector SVG still rasterizes crisp at the requested target size.
        if (QImageReader::supportedImageFormats().contains("svg")) {
            const QString smallSvg = dir.filePath("icon.svg");
            write(smallSvg,
                  "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"12\" viewBox=\"0 0 24 12\">"
                  "<rect width=\"24\" height=\"12\" fill=\"#ff0000\"/></svg>");
            const QImage svgThumb = thumbnails.load(smallSvg, "image/svg+xml", 256);
            QCOMPARE(svgThumb.size(), QSize(256, 128));
            QCOMPARE(svgThumb.pixelColor(10, 10), QColor(Qt::red));
        }
    }

    void thumbnailsPdfPageDoesNotDeadlockOnLargeStderr()
    {
        QTemporaryDir dir;
        QImage frame(48, 64, QImage::Format_RGB32);
        frame.fill(Qt::darkGreen);
        const QString framePath = dir.filePath("frame.png");
        QVERIFY(frame.save(framePath));

        const QString binDir = dir.filePath("bin");
        QDir().mkpath(binDir);
        const QString fdsFile = dir.filePath("pdftoppm_fds.txt");
        const QString fakePdftoppm = binDir + "/pdftoppm";
        // Verify stdin/stdout/stderr are redirected to /dev/null (avoiding
        // unbounded buffering or pipe deadlock) and large writes succeed.
        write(fakePdftoppm,
              "#!/bin/sh\n"
              "fd0=$(readlink /proc/$$/fd/0)\n"
              "fd1=$(readlink /proc/$$/fd/1)\n"
              "fd2=$(readlink /proc/$$/fd/2)\n"
              "printf '%s\\n%s\\n%s\\n' \"$fd0\" \"$fd1\" \"$fd2\" > \"" + fdsFile.toUtf8() + "\"\n"
              "head -c 131072 /dev/zero | tr '\\0' 'e' >&2\n"
              "head -c 131072 /dev/zero | tr '\\0' 'o'\n"
              "for out; do :; done\n"
              "cp \"" + framePath.toUtf8() + "\" \"${out}.png\"\n");
        QVERIFY(QFile::setPermissions(fakePdftoppm, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

        const QString pdf = dir.filePath("noisy.pdf");
        write(pdf, "%PDF-1.4\n");

        const auto restorePath = pathAt(binDir + ":" + QString::fromLocal8Bit(qgetenv("PATH")));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")}, {}, 2000);
        QElapsedTimer timer;
        timer.start();
        const QImage page = thumbnails.load(pdf, "application/pdf", 128);
        QVERIFY2(timer.elapsed() < 1500, qPrintable(QString("pdftoppm stalled for %1 ms").arg(timer.elapsed())));
        QCOMPARE(page.size(), QSize(48, 64));
        QCOMPARE(page.pixelColor(4, 4), QColor(Qt::darkGreen));
        const QStringList fds = QString::fromUtf8(contents(fdsFile)).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(fds, QStringList({"/dev/null", "/dev/null", "/dev/null"}));
    }

    void thumbnailsFollowWhatAFileHoldsWhenItsNameSaysNothing()
    {
        // A picture or a PDF whose name gives no type is thumbnailed as what it holds, and a name that gives one is believed.
        QTemporaryDir dir;
        QImage picture(64, 32, QImage::Format_RGB32);
        picture.fill(Qt::green);
        const QString bare = dir.filePath("holiday"), odd = dir.filePath("holiday.oxQCuj"), zip = dir.filePath("holiday.zip");
        for (const QString &copy : {bare, odd, zip})
            QVERIFY(picture.save(copy, "PNG"));
        QImage frame(40, 20, QImage::Format_RGB32);
        frame.fill(Qt::blue);
        QVERIFY(frame.save(dir.filePath("frame.png")));
        write(dir.filePath("pdf.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/cp \"" + dir.filePath("frame.png").toUtf8() + "\" %o\nMimeType=application/pdf;\n");
        write(dir.filePath("report.download"), "%PDF-1.4\n1 0 obj\n");
        write(dir.filePath("blob"), QByteArray("\0\1\2\3", 4));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()});
        const QString unnamed = "application/octet-stream";

        // Qt's own reader keeps small raster pictures at their native size; the thumbnailer's frame comes as it was made.
        QCOMPARE(thumbnails.load(bare, unnamed, 128).size(), QSize(64, 32));
        QCOMPARE(thumbnails.load(odd, unnamed, 128).size(), QSize(64, 32));
        QCOMPARE(thumbnails.load(dir.filePath("report.download"), unnamed, 128).size(), QSize(40, 20));
        // The name said a type: the file isn't read to doubt it.
        QVERIFY(thumbnails.load(zip, "application/zip", 128).isNull());
        // Nothing can draw these bytes, so nothing failed.
        QVERIFY(thumbnails.load(dir.filePath("blob"), unnamed, 128).isNull());
        QVERIFY(!QFile::exists(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(dir.filePath("blob")))));
        // A pipe is told by its kind and never opened: with nobody writing, the open would wait for good.
        const QString pipe = dir.filePath("events");
        QCOMPARE(mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
        QCOMPARE(FolderModel::typeByContent(pipe, unnamed), QString("inode/fifo"));
    }

    void thumbnailsMatchATypeNamedByItsAlias()
    {
        QTemporaryDir dir;
        QImage page(64, 96, QImage::Format_RGB32);
        page.fill(Qt::green);
        QVERIFY(page.save(dir.filePath("page.png")));
        QVERIFY(QDir(dir.path()).mkdir("system") && QDir(dir.path()).mkdir("user"));
        // Like evince, the user's .thumbnailer file names comic books and icons only by an alias.
        write(dir.filePath("user/comics.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/cp \"" + dir.filePath("page.png").toUtf8() + "\" %o\n"
              "MimeType=application/x-cbz;image/x-icon;application/x-nothing-here;application/x-cbr;\n");
        write(dir.filePath("user/rar.thumbnailer"), "[Thumbnailer Entry]\nExec=/bin/true %i\nMimeType=application/vnd.comicbook-rar;\n");
        write(dir.filePath("system/icons.thumbnailer"), "[Thumbnailer Entry]\nExec=/bin/false %i\nMimeType=image/vnd.microsoft.icon;\n");
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("system"), dir.filePath("user")});

        write(dir.filePath("issue.cbz"), "not really a zip");
        const QImage thumb = thumbnails.load(dir.filePath("issue.cbz"), "application/vnd.comicbook+zip", 128);
        QCOMPARE(thumb.pixelColor(0, 0), QColor(Qt::green));
        // The later directory still wins when its file names the type by an alias.
        QVERIFY(thumbnails.thumbnailerFor("image/vnd.microsoft.icon").startsWith("/bin/cp"));
        // Within one directory the file that names the type itself wins, whichever file is read first.
        QCOMPARE(QMimeDatabase().mimeTypeForName("application/x-cbr").name(), QString("application/vnd.comicbook-rar"));
        QVERIFY(thumbnails.thumbnailerFor("application/vnd.comicbook-rar").startsWith("/bin/true"));
        // A type the MIME database doesn't know is matched by the name the file gives, and by no other.
        QVERIFY(thumbnails.thumbnailerFor("application/x-nothing-here").startsWith("/bin/cp"));
        QVERIFY(thumbnails.thumbnailerFor("").isEmpty());
    }

    void thumbnailsCancelRunningHelpersAndAvoidFailureMarker()
    {
        QTemporaryDir dir;
        const QString script = dir.filePath("hang.sh");
        write(script, "sleep 300 &\necho $! > \"$1.helper\"\nwait\n");
        write(dir.filePath("slow.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/sh \"" + script.toUtf8() + "\" %i %o\nMimeType=application/x-slow-cancel;\n");

        QStringList clips;
        for (int i = 0; i < 6; ++i) {
            const QString clip = dir.filePath(QString("clip_%1.bin").arg(i));
            write(clip, "x");
            clips << clip;
        }
        const QString picture = dir.filePath("fast.png");
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(picture, "PNG"));

        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()}, {}, 10000);
        ThumbnailProvider provider(&thumbnails);
        QList<QQuickImageResponse *> busy;
        // Shared, not on the stack: if a check below fails and returns early, a
        // finished() still queued for a cancelled response must not land in a
        // later test and write into this function's dead frame.
        const auto finished = std::make_shared<QList<int>>(clips.size(), 0);
        for (int i = 0; i < clips.size(); ++i) {
            const QString id = "128/1/application%2Fx-slow-cancel/"
                               + QString::fromUtf8(QUrl::toPercentEncoding(clips[i]));
            auto *r = provider.requestImageResponse(id, {});
            QObject::connect(r, &QQuickImageResponse::finished, r, [finished, i] { (*finished)[i] = 1; });
            busy << r;
        }
        // Wait for a helper process to start and record its child PID. Only
        // as many run at once as the provider has slots, as few as two, and
        // which requests get them first isn't fixed, so any clip's will do.
        QString started;
        QTRY_VERIFY([&] {
            for (const QString &clip : clips) {
                if (QFileInfo(clip + ".helper").size() > 0)
                    started = clip + ".helper";
            }
            return !started.isEmpty();
        }());
        QFile noted(started);
        QVERIFY(noted.open(QIODevice::ReadOnly));
        const int childPid = QString::fromLatin1(noted.readAll()).trimmed().toInt();
        QVERIFY(childPid > 0);

        QElapsedTimer timer;
        timer.start();
        for (auto *r : busy)
            r->cancel();

        const QString fastId = "128/1/image%2Fpng/" + QString::fromUtf8(QUrl::toPercentEncoding(picture));
        auto *fast = provider.requestImageResponse(fastId, {});
        QSignalSpy fastDone(fast, &QQuickImageResponse::finished);
        QVERIFY(fastDone.wait(1500));
        QVERIFY2(timer.elapsed() < 1500, qPrintable(QString("took %1 ms").arg(timer.elapsed())));
        QVERIFY(fast->errorString().isEmpty());
        fast->deleteLater();

        QTRY_VERIFY(std::all_of(finished->begin(), finished->end(), [](int v) { return v == 1; }));
        for (auto *r : busy)
            r->deleteLater();
        QTRY_VERIFY(ended(childPid));
        // Cancelled work must not leave failure markers behind.
        for (const QString &clip : clips)
            QVERIFY(!QFile::exists(dir.filePath("cache/fail/folio/" + Thumbnails::cacheKey(clip))));

        // A thumbnailer executable removed after discovery must return immediately
        // instead of waiting out the full patience timeout.
        const QString goneScript = dir.filePath("gone.sh");
        write(goneScript, "#!/bin/sh\nexit 0\n");
        QFile::setPermissions(goneScript, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        write(dir.filePath("gone.thumbnailer"),
              "[Thumbnailer Entry]\nExec=\"" + goneScript.toUtf8() + "\" %i %o\nMimeType=application/x-gone-helper;\n");
        Thumbnails withGone(dir.filePath("cache_gone"), {dir.path()}, {}, 10000);
        QVERIFY(!withGone.thumbnailerFor("application/x-gone-helper").isEmpty());
        QVERIFY(QFile::remove(goneScript));
        const QString sample = dir.filePath("sample.gone");
        write(sample, "x");
        QElapsedTimer goneTimer;
        goneTimer.start();
        QVERIFY(withGone.load(sample, "application/x-gone-helper", 128).isNull());
        QVERIFY2(goneTimer.elapsed() < 1000, qPrintable(QString("missing helper waited %1 ms").arg(goneTimer.elapsed())));
    }

    void thumbnailsServeCachedImagesWhileGeneratorsAreBusy()
    {
        QTemporaryDir dir;
        const QString started = dir.filePath("started");
        const QString script = dir.filePath("hang.sh");
        write(script, "echo . >> \"" + started.toUtf8() + "\"\nsleep 30\n");
        write(dir.filePath("slow.thumbnailer"),
              "[Thumbnailer Entry]\nExec=/bin/sh \"" + script.toUtf8() + "\" %i %o\nMimeType=application/x-slow-busy;\n");

        const QString cached = dir.filePath("ready.png");
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::cyan);
        QVERIFY(img.save(cached, "PNG"));

        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()}, {}, 10000);
        QVERIFY(!thumbnails.load(cached, "image/png", 128).isNull());

        ThumbnailProvider provider(&thumbnails);
        QList<QQuickImageResponse *> busy;
        const auto cancelBusy = qScopeGuard([&] {
            // Cancel slow jobs on any exit so teardown finishes immediately.
            for (auto *r : busy) {
                r->cancel();
                QObject::connect(r, &QQuickImageResponse::finished, r, &QObject::deleteLater);
            }
        });
        for (int i = 0; i < 6; ++i) {
            const QString clip = dir.filePath(QString("busy_%1.bin").arg(i));
            write(clip, "x");
            const QString id = "128/1/application%2Fx-slow-busy/"
                               + QString::fromUtf8(QUrl::toPercentEncoding(clip));
            busy << provider.requestImageResponse(id, {});
        }
        const int poolSlots = qBound(2, QThread::idealThreadCount() / 2, 6);
        QTRY_VERIFY(contents(started).count('\n') >= poolSlots);

        QElapsedTimer timer;
        timer.start();
        const QString cachedId = "128/1/image%2Fpng/" + QString::fromUtf8(QUrl::toPercentEncoding(cached));
        auto *hit = provider.requestImageResponse(cachedId, {});
        QSignalSpy hitDone(hit, &QQuickImageResponse::finished);
        QVERIFY(hitDone.wait(500));
        QVERIFY2(timer.elapsed() < 500, qPrintable(QString("cached hit took %1 ms").arg(timer.elapsed())));
        QVERIFY(hit->errorString().isEmpty());
        hit->deleteLater();
    }

    void thumbnailResponsesFinishOnTheirOwnThread()
    {
        // Qt's pixmap reader deletes a response as soon as finished() reaches it,
        // so emitting finished() from a pool thread let the response be freed
        // under the emitting worker (#283).
        QTemporaryDir dir;
        const QString picture = dir.filePath("pic.png");
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::green);
        QVERIFY(img.save(picture, "PNG"));
        const QString note = dir.filePath("note.txt");
        write(note, "hello world");

        QEventLoop loop;
        Thumbnails thumbnails(dir.filePath("cache"), {dir.path()}, {}, 10000);
        ThumbnailProvider provider(&thumbnails);
        const QString encodedPic = QString::fromUtf8(QUrl::toPercentEncoding(picture));
        const QString encodedNote = QString::fromUtf8(QUrl::toPercentEncoding(note));
        const QStringList ids = {
            "128/1/image%2Fpng/" + encodedPic,
            "cached/128/128/1/" + encodedPic,
            "sharp/512/1/image%2Fpng/" + encodedPic,
            "page/128/1/ffffff/000000/" + encodedNote,
            "unrecognized",
        };
        QThread *const expected = QThread::currentThread();
        const int rounds = 50;
        const int total = rounds * ids.size();
        const auto done = std::make_shared<std::atomic_int>(0);
        const auto wrongThread = std::make_shared<std::atomic_int>(0);
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(5000);
        for (int round = 0; round < rounds; ++round) {
            for (const QString &id : ids) {
                auto *r = provider.requestImageResponse(id, {});
                QObject::connect(r, &QQuickImageResponse::finished, r,
                                 [expected, done, wrongThread, total, &loop] {
                                     if (QThread::currentThread() != expected)
                                         wrongThread->fetch_add(1, std::memory_order_relaxed);
                                     if (done->fetch_add(1, std::memory_order_acq_rel) + 1 == total)
                                         QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
                                 },
                                 Qt::DirectConnection);
                QObject::connect(r, &QQuickImageResponse::finished, r, &QObject::deleteLater);
            }
        }
        if (done->load(std::memory_order_acquire) < total)
            loop.exec();
        QCOMPARE(done->load(std::memory_order_acquire), total);
        QCOMPARE(wrongThread->load(std::memory_order_relaxed), 0);
    }

    void previewerPicksAViewerForEachType()
    {
        QCOMPARE(Previewer::viewerFor("image/png", false), QString("image"));
        QCOMPARE(Previewer::viewerFor("image/gif", false), QString("animated"));
        QCOMPARE(Previewer::viewerFor("image/x-canon-cr2", false), QString("thumbnail"));
        QCOMPARE(Previewer::viewerFor("video/mp4", false), QString("video"));
        QCOMPARE(Previewer::viewerFor("audio/mpeg", false), QString("audio"));
        QCOMPARE(Previewer::viewerFor("application/pdf", false), QString("pdf"));
        QCOMPARE(Previewer::viewerFor("text/markdown", false), QString("markdown"));
        QCOMPARE(Previewer::viewerFor("text/x-c++src", false), QString("text"));
        QCOMPARE(Previewer::viewerFor("application/x-shellscript", false), QString("text"));
        QCOMPARE(Previewer::viewerFor("application/zip", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("application/x-compressed-tar", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("application/x-xz-compressed-tar", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("application/x-lzma-compressed-tar", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("application/x-lzip-compressed-tar", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("application/x-iso9660-image", false), QString("archive"));
        // bsdtar can't list a lone compressed file, so it stays as 0.2.0 showed it.
        QCOMPARE(Previewer::viewerFor("application/gzip", false), QString("other"));
        QCOMPARE(Previewer::viewerFor("application/zstd", false), QString("other"));
        QCOMPARE(Previewer::viewerFor("application/x-xz", false), QString("other"));
        QCOMPARE(Previewer::viewerFor("application/x-sharedlib", false), QString("other"));
        QCOMPARE(Previewer::viewerFor("inode/directory", true), QString("folder"));
    }

    void previewerReadsTextButNotBinaries()
    {
        QTemporaryDir dir;
        write(dir.filePath("notes.txt"), "hello\nworld\n");
        write(dir.filePath("blob.txt"), QByteArray("abc\0def", 7));
        QCOMPARE(Previewer::readText(dir.filePath("notes.txt")), QString("hello\nworld\n"));
        QVERIFY(Previewer::readText(dir.filePath("blob.txt")).isEmpty());
        QCOMPARE(Previewer::readText(dir.filePath("notes.txt"), 5), QString("hello"));

        // A binary with a text name falls back to the plain file view.
        Previewer previewer;
        previewer.start(dir.filePath("blob.txt"), false, "name");
        QTRY_COMPARE(previewer.viewer(), QString("other"));
    }

    // The preview window loads as the app loads it, its shortcuts with it.
    void previewWindowLoads()
    {
        QTemporaryDir dir;
        write(dir.filePath("notes.txt"), "hello\n");
        Theme theme(dir.filePath("theme"));
        Translator translator(dir.filePath("language"), dir.path());
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        Previewer previewer;
        previewer.start(dir.filePath("notes.txt"), false, "name");
        QmlTestHost host(&thumbnails, false);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("previewer", &previewer);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")),
                 qPrintable(host.lastError + "\n" + host.warnings.join("\n")));
        host.root->setProperty("helpVisible", true);
        QCoreApplication::processEvents();
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));

        auto *window = qobject_cast<QQuickWindow *>(host.root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QQuickItem *search = nullptr;
        auto findSearch = [&]() { return window->findChild<QQuickItem *>("helpSearchField"); };
        QTRY_VERIFY((search = findSearch()) != nullptr);
        QTRY_VERIFY(search->hasActiveFocus());

        // Typing a multi-word query with Space and '?' in PreviewWindow stays in
        // the Help search field instead of triggering Space-to-close or '?' toggle.
        for (const QChar ch : QStringLiteral("zoom in"))
            QTest::keyClick(window, ch.toLatin1());
        QTRY_COMPARE(search->property("text").toString(), QStringLiteral("zoom in"));
        QVERIFY(window->property("helpVisible").toBool());

        QTest::keyClick(window, Qt::Key_Question);
        QTRY_COMPARE(search->property("text").toString(), QStringLiteral("zoom in?"));
        QVERIFY(window->property("helpVisible").toBool());

        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!window->property("helpVisible").toBool());
    }

    void previewClosesWhenItsFileIsOpened()
    {
        // Enter and the Open button hand the file to its app, and the preview closes: it stays only when nothing opened.
        QTemporaryDir home;
        write(home.filePath("notes.txt"), "hello\n");
        QStringList asked;
        QString problem;
        Previewer previewer([&](const QString &path) { asked << path; return problem; });
        QSignalSpy opened(&previewer, &Previewer::opened);

        // With nothing shown yet there is nothing to open.
        previewer.open();
        QCOMPARE(asked, QStringList());
        QCOMPARE(opened.count(), 0);

        previewer.start(home.filePath("notes.txt"), false, "name");
        QTRY_COMPARE(previewer.viewer(), QString("text"));
        Theme theme(home.filePath("theme"));
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        QSignalSpy quit(&engine, &QQmlEngine::quit);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", &previewer);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine, QUrl::fromLocalFile(sourceFolder() + "/PreviewWindow.qml"));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));

        // An app that could not be started leaves the preview where it was.
        problem = "No app is set up to open notes.txt.";
        QTest::ignoreMessage(QtWarningMsg, "No app is set up to open notes.txt.");
        previewer.open();
        QCOMPARE(asked, QStringList{home.filePath("notes.txt")});
        QCOMPARE(opened.count(), 0);
        QCOMPARE(quit.count(), 0);

        problem.clear();
        previewer.open();
        QCOMPARE(asked.size(), 2);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(quit.count(), 1);
    }

    void previewerNamesAFileByWhatItHoldsWhenItsNameSaysNothing()
    {
        // A PDF or a text whose name gives no type is shown as what it holds, read off the UI thread like a text's opening.
        QTemporaryDir dir;
        const QString pdf = dir.filePath("report.download"), notes = dir.filePath("notes"), blob = dir.filePath("blob");
        const QString claimed = dir.filePath("report.zip"), download = dir.filePath("paper.oxQCuj");
        write(pdf, "%PDF-1.4\n1 0 obj\n");
        write(notes, "hello\nworld\n");
        write(download, "");
        write(blob, QByteArray("\0\1\2\3", 4));
        write(claimed, "%PDF-1.4\n1 0 obj\n");
        Previewer previewer;
        previewer.start(pdf, false, "name");
        QCOMPARE(previewer.viewer(), QString("other"));
        QTRY_COMPARE(previewer.viewer(), QString("pdf"));
        QCOMPARE(previewer.item().value("mime").toString(), QString("application/pdf"));
        QCOMPARE(previewer.item().value("kind").toString(), QString("pdf"));
        QCOMPARE(previewer.type(), QMimeDatabase().mimeTypeForName("application/pdf").comment());

        // What it holds is text: its opening is read too.
        previewer.show(notes);
        QTRY_COMPARE(previewer.text(), QString("hello\nworld\n"));
        QCOMPARE(previewer.viewer(), QString("text"));

        // A file shown while still empty and filled since is read again at its next showing.
        previewer.show(download);
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QCOMPARE(previewer.viewer(), QString("other"));
        previewer.show(notes);
        write(download, "%PDF-1.4\n1 0 obj\n");
        previewer.show(download);
        QTRY_COMPARE(previewer.viewer(), QString("pdf"));

        // Bytes nothing knows stay a plain file, and a name that said a type is believed.
        for (const QString &plain : {blob, claimed}) {
            previewer.show(plain);
            QThreadPool::globalInstance()->waitForDone();
            QCoreApplication::processEvents();
            QCOMPARE(previewer.viewer(), QString(plain == blob ? "other" : "archive"));
        }
        QCOMPARE(previewer.item().value("mime").toString(), QString("application/zip"));
    }

    // A file with no preview is named, and its extension shown, as written,
    // however much they look like markup.
    void previewWindowDrawsNamesAsPlainText()
    {
        QTemporaryDir dir;
        write(dir.filePath("x.<b>ty"), QByteArray("abc\0def", 7));
        Theme theme(dir.filePath("theme"));
        Translator translator(dir.filePath("language"), dir.path());
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        Previewer previewer;
        previewer.start(dir.filePath("x.<b>ty"), false, "name");
        QmlTestHost host(&thumbnails, false);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("previewer", &previewer);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QTRY_COMPARE(previewer.viewer(), QString("other"));
        const auto formatOf = [&](const QString &text) {
            int format = -1;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->property("text").toString() == text && item->property("textFormat").isValid())
                    format = item->property("textFormat").toInt();
                for (auto *child : item->childItems())
                    walk(child);
            };
            walk(window->contentItem());
            return format;
        };
        QTRY_COMPARE(formatOf("x.<b>ty"), int(Qt::PlainText));
        QTRY_COMPARE(formatOf("<B>TY"), int(Qt::PlainText));
    }

    void previewerShowsOnlyWhatLaysOutQuickly()
    {
        // The preview lays out all it's given on its UI thread, about a
        // third of a millisecond per KB: a long log is cut to its opening
        // part, at the end of a line.
        QTemporaryDir dir;
        QByteArray log;
        for (int i = 0; log.size() < 300 * 1024; ++i)
            log += "line " + QByteArray::number(i) + " of the log\n";
        write(dir.filePath("big.log"), log);
        const QString opening = Previewer::readText(dir.filePath("big.log"));
        QVERIFY(opening.size() <= 128 * 1024);
        QVERIFY(opening.size() > 100 * 1024);
        QVERIFY(opening.endsWith("of the log\n"));

        // Markdown tables cost far more: 16 KB of one kept the preview
        // frozen for 150 ms, and a few MB for many seconds. The text stops
        // at the row where its tables pass 600 cells; prose, and a lone
        // line of | that isn't a table, are left alone.
        QByteArray table = "# Rows\n\n| a | b | c |\n|---|---|---|\n";
        for (int i = 0; i < 5000; ++i)
            table += "| " + QByteArray::number(i) + " | x | y |\n";
        write(dir.filePath("rows.md"), table);
        Previewer previewer;
        previewer.start(dir.filePath("rows.md"), false, "name");
        QTRY_VERIFY(!previewer.text().isEmpty());
        QCOMPARE(previewer.viewer(), QString("markdown"));
        QVERIFY(previewer.text().startsWith("# Rows\n\n| a | b | c |\n|---|---|---|\n| 0 | x | y |\n"));
        QVERIFY(previewer.text().count('|') <= 600);
        QVERIFY(previewer.text().count('|') > 500);
        QVERIFY(previewer.text().endsWith(" | x | y |\n"));
        const QString prose = QString("Words, words.\n").repeated(2000);
        QCOMPARE(Previewer::markdownOpening(prose), prose);
        const QString pipes = QString("|").repeated(2000) + "\nafter\n";
        QCOMPARE(Previewer::markdownOpening(pipes), QString("|").repeated(2000) + "\n");

        // A code example full of | isn't a table: what follows it stays.
        QString code = "# Usage\n\n```\n";
        for (int i = 0; i < 400; ++i)
            code += "a | b | c\n";
        code += "```\n\nThe end.\n";
        QCOMPARE(Previewer::markdownOpening(code, 600), code);

        // Four spaces before ``` make indented code, not a fence, and ~~~
        // doesn't close a ``` fence: the table after either still counts.
        QString rows;
        for (int i = 0; i < 400; ++i)
            rows += "| a | b |\n";
        for (const QString &example : {QString("    ```\n\n"), QString("```\n~~~\n```\n\n")})
            QVERIFY(Previewer::markdownOpening(example + rows, 600).count('|') <= 600);

        // A single line of three-byte characters is cut between characters,
        // never inside one.
        QTemporaryDir unicode;
        write(unicode.filePath("one-line.txt"), QString(50000, QChar(0x20AC)).toUtf8());
        const QString read = Previewer::readText(unicode.filePath("one-line.txt"), 131072);
        QVERIFY(!read.contains(QChar::ReplacementCharacter));
        QCOMPARE(read.size(), 131072 / 3);

        // A longer fence holds shorter ones as code, and only its own length
        // closes it: the table after it still counts.
        QString longFence = "````\n```\nnot a close\n````\n\n";
        for (int i = 0; i < 400; ++i)
            longFence += "| a | b | c |\n";
        QVERIFY(Previewer::markdownOpening(longFence, 600).count('|') <= 600 + 4);
    }

    void previewSharesAnInFlightDecodeAcrossReloads()
    {
        // A window learning its final display scale makes the picture ask
        // for its pixels again while the first decode is still running.
        // That reload must join the decode in flight, not start a second.
        struct GatedImages : QQuickImageProvider {
            GatedImages() : QQuickImageProvider(QQuickImageProvider::Image) {}
            std::atomic<int> reads{0};
            QSemaphore release;
            QImage requestImage(const QString &, QSize *size, const QSize &) override
            {
                if (reads.fetch_add(1) == 0)
                    release.acquire();
                QImage image(200, 100, QImage::Format_RGB32);
                image.fill(Qt::darkCyan);
                *size = image.size();
                return image;
            }
        };
        QTemporaryDir home;
        const QString path = home.filePath("picture.png");
        QImage picture(200, 100, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(path));
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QCOMPARE(thumbnails.load(path, "image/png", 256).size(), QSize(200, 100));
        Theme theme(home.filePath("theme"));
        QQmlEngine engine;
        auto *images = new GatedImages;
        engine.addImageProvider("gated", images);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        const auto unblock = qScopeGuard([&] { images->release.release(); });
        QQmlComponent stand(&engine);
        stand.setData("import QtQml\n"
                      "QtObject {\n"
                      "    signal changed\n"
                      "    signal opened\n"
                      "    property var item\n"
                      "    property string viewer: 'image'\n"
                      "    property string url: 'image://gated/picture'\n"
                      "    property int count: 1\n"
                      "    property int index: 0\n"
                      "    property string type: 'PNG'\n"
                      "    property string text\n"
                      "}\n",
                      QUrl());
        std::unique_ptr<QObject> preview(stand.create());
        QVERIFY2(preview, qPrintable(stand.errorString()));
        QVERIFY(preview->setProperty("item", QVariantMap{
            {"name", "Picture"}, {"path", path}, {"mime", "image/png"},
            {"size", QFileInfo(path).size()}, {"modified", QFileInfo(path).lastModified()}
        }));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", preview.get());
        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewWindow.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *view = root->property("view").value<QQuickItem *>();
        QVERIFY(view);
        auto *image = view->property("source").value<QObject *>();
        auto *thumbnail = view->findChild<QQuickItem *>("previewThumbnail");
        QVERIFY(image);
        QVERIFY(thumbnail);
        QTRY_COMPARE(images->reads.load(), 1);
        QTRY_VERIFY(thumbnail->isVisible());
        QCOMPARE(view->property("natural").toSize(), picture.size());
        QCOMPARE(thumbnail->size(), QSizeF(picture.size()));
        // Turning the cache off and on drops and re-requests the image as a
        // scale change does, while leaving its source alone.
        QVERIFY(image->setProperty("cache", false));
        QVERIFY(image->setProperty("cache", true));
        images->release.release();
        QTRY_COMPARE(image->property("status").toInt(), 1);
        QCOMPARE(images->reads.load(), 1);
        QVERIFY(!thumbnail->isVisible());
        QVERIFY(thumbnail->property("source").toUrl().isEmpty());
        QCOMPARE(view->property("natural").toSize(), picture.size());
        QVERIFY(!QFile::exists(home.filePath("cache/normal/" + Thumbnails::cacheKey(path))));
    }

    void previewerStepsThroughTheFolder()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("album");
        write(dir.filePath("a.md"), "# A");
        write(dir.filePath("b.txt"), "b");
        write(dir.filePath("c.pdf"), "%PDF");
        write(dir.filePath(".hidden"), "h");

        Previewer previewer;
        QSignalSpy changed(&previewer, &Previewer::changed);
        previewer.start(dir.filePath("b.txt"), false, "name");
        // Shown at once, before the folder is listed.
        QCOMPARE(previewer.item().value("name").toString(), QString("b.txt"));
        QTRY_COMPARE(previewer.text(), QString("b"));

        // The listing moves the index without touching what's shown, which
        // would restart a playing video. Mixed by default: a.md, album, b.txt, c.pdf.
        const int shown = changed.count();
        QTRY_COMPARE(previewer.count(), 4);
        QCOMPARE(previewer.index(), 2);
        QCOMPARE(changed.count(), shown);
        previewer.previous();
        QCOMPARE(previewer.viewer(), QString("folder"));
        QTRY_COMPARE(previewer.item().value("itemCount").toInt(), 0);
        previewer.previous();
        QCOMPARE(previewer.viewer(), QString("markdown"));
        previewer.previous();
        QCOMPARE(previewer.index(), 0);
        previewer.next();
        previewer.next();
        previewer.next();
        QCOMPARE(previewer.viewer(), QString("pdf"));
        previewer.next();
        QCOMPARE(previewer.index(), 3);

        // With foldersFirst enabled, album comes first: album, a.md, b.txt, c.pdf.
        Previewer grouped;
        grouped.start(dir.filePath("b.txt"), false, "name", true);
        QTRY_COMPARE(grouped.count(), 4);
        QCOMPARE(grouped.index(), 2);
        grouped.previous();
        QCOMPARE(grouped.viewer(), QString("markdown"));
        grouped.previous();
        QCOMPARE(grouped.viewer(), QString("folder"));

        // Live toggle over stdin updates sibling order without changing what's shown.
        grouped.show(dir.filePath("a.md"));
        QCOMPARE(grouped.index(), 1);
        QSignalSpy relisted(&grouped, &Previewer::listed);
        grouped.receive("folders-first 0");
        QVERIFY(relisted.wait(3000));
        QCOMPARE(grouped.item().value("name").toString(), QString("a.md"));
        QCOMPARE(grouped.index(), 0);
        grouped.receive("folders-first 1");
        QVERIFY(relisted.wait(3000));
        QCOMPARE(grouped.item().value("name").toString(), QString("a.md"));
        QCOMPARE(grouped.index(), 1);

        // Folio pointing at a sibling keeps the list; another folder starts over.
        previewer.show(dir.filePath("a.md"));
        QCOMPARE(previewer.index(), 0);
        QCOMPARE(previewer.count(), 4);
        QTemporaryDir other;
        write(other.filePath("x.txt"), "x");
        write(other.filePath("y.txt"), "y");
        previewer.show(other.filePath("y.txt"));
        QCOMPARE(previewer.count(), 1);
        QCOMPARE(previewer.index(), 0);
        QTRY_COMPARE(previewer.count(), 2);
        QCOMPARE(previewer.index(), 1);
        QVERIFY(changed.count() > 0);
    }

    void previewerReadsOffTheUiThread()
    {
        // A big folder, or any file on a slow mount, would hold up the
        // window for as long as reading it takes, so an item shows at once
        // and its text, or a folder's count and first pictures, follow.
        QTemporaryDir dir;
        write(dir.filePath("notes.txt"), "hello");
        QDir(dir.path()).mkdir("album");
        write(dir.filePath("album/a.jpg"), "x");
        Previewer previewer;
        previewer.start(dir.filePath("notes.txt"), false, "name");
        QCOMPARE(previewer.text(), QString());
        QTRY_COMPARE(previewer.text(), QString("hello"));
        previewer.show(dir.filePath("album"));
        QCOMPARE(previewer.item().value("itemCount").toInt(), -1);
        QTRY_COMPARE(previewer.item().value("itemCount").toInt(), 1);

        // What's read for an item left behind is dropped.
        previewer.show(dir.filePath("notes.txt"));
        previewer.show(dir.filePath("album"));
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QCOMPARE(previewer.text(), QString());
    }

    void previewerCountsHiddenFilesWhenTheyShow()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("dots");
        write(dir.filePath("dots/.config"), "c");

        // The first folder shown counts what Folio's tile counts.
        Previewer previewer;
        previewer.start(dir.filePath("dots"), true, "name");
        QTRY_COMPARE(previewer.item().value("itemCount").toInt(), 1);
    }

    void previewerPeeksIntoFolders()
    {
        // A folder's first pictures are for the preview window, so its item
        // has them and the folder model's (which never fills them) doesn't.
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("album");
        write(dir.filePath("album/a.jpg"), "x");
        Previewer previewer;
        previewer.start(dir.filePath("album"), false, "name");
        QTRY_COMPARE(previewer.item().value("peek").toStringList(), QStringList({dir.filePath("album/a.jpg")}));
        QVERIFY(!FolderModel::toMap(FolderModel::Entry()).contains("peek"));
    }

    void previewerStepsByRowOnItsOwn()
    {
        QTemporaryDir dir;
        write(dir.filePath("a.png"), "a");
        write(dir.filePath("b.png"), "b");
        write(dir.filePath("c.png"), "c");

        // Without a Folio window to ask for the row above or below, ↑ and ↓
        // fall back to the previous and next file.
        Previewer previewer;
        previewer.start(dir.filePath("b.png"), false, "name");
        QTRY_COMPARE(previewer.count(), 3);
        QCOMPARE(previewer.index(), 1);
        previewer.stepRow(1);
        QCOMPARE(previewer.index(), 2);
        previewer.stepRow(1);
        QCOMPARE(previewer.index(), 2);
        previewer.stepRow(-1);
        previewer.stepRow(-1);
        QCOMPARE(previewer.index(), 0);
    }

    void previewerLetsArrowsGoUntilFolioHasStepped()
    {
        QTemporaryDir dir;
        for (const char *name : {"a.png", "b.png", "c.png", "d.png"})
            write(dir.filePath(name), "x");

        Previewer previewer;
        previewer.connectToFolio(false);
        QSignalSpy reported(&previewer, &Previewer::reported);
        previewer.start(dir.filePath("a.png"), false, "name");
        QTRY_COMPARE(previewer.count(), 4);

        // ↓ then → and ↓ before Folio answers: they're let go, rather than
        // taken from a.png (undoing the move) or replayed past c.png before
        // it's been looked at.
        previewer.stepRow(1);
        previewer.next();
        previewer.stepRow(1);
        QCOMPARE(reported.count(), 1);
        QCOMPARE(reported.at(0).at(0).toString(), QString("step 1"));
        previewer.receive(dir.filePath("c.png"));
        previewer.receive("stepped");
        QCOMPARE(previewer.index(), 2);
        QCOMPARE(reported.count(), 1);
        // Once it has, the arrows are taken from where Folio moved to.
        previewer.next();
        QCOMPARE(previewer.index(), 3);
        QCOMPARE(reported.count(), 2);
        QCOMPARE(reported.at(1).at(0).toString(), QFileInfo(dir.filePath("d.png")).absoluteFilePath());

        // At the last row Folio doesn't move, and only says it has stepped.
        previewer.stepRow(1);
        previewer.receive("stepped");
        QCOMPARE(previewer.index(), 3);
        previewer.previous();
        QCOMPARE(previewer.index(), 2);

        // A reply that never comes stills the arrows for a moment only.
        previewer.stepRow(-1);
        previewer.previous();
        QCOMPARE(previewer.index(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            if (previewer.index() == 2)
                previewer.previous();
            return previewer.index() == 1;
        }()), 2500);
    }

    void previewerSaysWhileItReadsText()
    {
        QTemporaryDir dir;
        write(dir.filePath("long.txt"), QByteArray(4096, 'x'));
        write(dir.filePath("b.png"), "b");

        Previewer previewer;
        previewer.start(dir.filePath("long.txt"), false, "name");
        QVERIFY(previewer.readingText());
        QTRY_VERIFY(!previewer.readingText());
        QCOMPARE(previewer.text().size(), 4096);
        previewer.show(dir.filePath("b.png"));
        QVERIFY(!previewer.readingText());

        // A file its name gives no type might be a long text too, until
        // what it holds has been read.
        write(dir.filePath("NOTES"), QByteArray(4096, 'x'));
        previewer.show(dir.filePath("NOTES"));
        QVERIFY(previewer.readingText());
        QTRY_VERIFY(!previewer.readingText());
        QCOMPARE(previewer.viewer(), QString("text"));
    }

    void archivesListTheirNames()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("files/sub dir");
        write(dir.filePath("files/sub dir/a b.txt"), "x");
        // bsdtar escapes a backslash in what it lists (a zip would take it for a folder).
        write(dir.filePath("files/café \\ two.txt"), "x");
        QCOMPARE(QProcess::execute("bsdtar", {"-cf", dir.filePath("project.tar"), "-C", dir.filePath("files"), "sub dir", "café \\ two.txt"}), 0);
        const QString names = "sub dir/\nsub dir/a b.txt\ncafé \\ two.txt";

        Backend backend(dir.path());
        backend.describe({{"path", dir.filePath("project.tar")}, {"kind", "archive"}, {"mime", "application/x-tar"}});
        QTRY_COMPARE(backend.details().value("text").toString(), names);
        Previewer previewer;
        previewer.start(dir.filePath("project.tar"), false, "name");
        QCOMPARE(previewer.viewer(), QString("archive"));
        QTRY_COMPARE(previewer.text(), names);

        // Past 500 names the rest aren't read.
        QDir(dir.path()).mkpath("many");
        for (int i = 0; i < 600; ++i)
            write(dir.filePath(QString("many/%1.txt").arg(i)), "x");
        QCOMPARE(QProcess::execute("bsdtar", {"-cf", dir.filePath("many.tar"), "-C", dir.filePath("many"), "."}), 0);
        const QStringList shown = Previewer::archiveNames(dir.filePath("many.tar")).split('\n');
        QCOMPARE(shown.size(), 501);
        QCOMPARE(shown.last(), QString("…"));
    }

    void archivesThatCantBeListedSaySo()
    {
        // bsdtar reads a text file as a list of names, then fails.
        QTemporaryDir dir;
        write(dir.filePath("notes.zip"), "hello\n");
        const QString sentence = "Couldn't list this archive.";

        Backend backend(dir.path());
        backend.describe({{"path", dir.filePath("notes.zip")}, {"kind", "archive"}, {"mime", "application/zip"}});
        QTRY_COMPARE(backend.details().value("text").toString(), sentence);
        Previewer previewer;
        previewer.start(dir.filePath("notes.zip"), false, "name");
        QTRY_COMPARE(previewer.text(), sentence);
    }

    void archiveNamesCancelsDrainsStderrAndPassesPassphrase()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("src");
        write(dir.filePath("src/a.txt"), "hello");
        const QString tar = dir.filePath("ok.tar");
        QCOMPARE(QProcess::execute("bsdtar", {"-cf", tar, "-C", dir.filePath("src"), "a.txt"}), 0);

        // Preserve `ok` semantics for valid, invalid, encrypted, and pre-cancelled calls.
        bool ok = false;
        QCOMPARE(Previewer::archiveNames(tar, 500, &ok), QString("a.txt"));
        QVERIFY(ok);

        const QString encZip = dir.filePath("enc.zip");
        QCOMPARE(QProcess::execute("bsdtar", {"--options", "zip:encryption=aes256", "--passphrase", "secret",
                                              "-acf", encZip, "-C", dir.filePath("src"), "a.txt"}), 0);
        ok = false;
        QCOMPARE(Previewer::archiveNames(encZip, 500, &ok), QString("a.txt"));
        QVERIFY(ok);

        const QString bad = dir.filePath("bad.zip");
        write(bad, "not an archive\n");
        ok = true;
        QCOMPARE(Previewer::archiveNames(bad, 500, &ok), QString("Couldn't list this archive."));
        QVERIFY(!ok);

        ok = true;
        QCOMPARE(Previewer::archiveNames(tar, 500, &ok, [] { return true; }), QString());
        QVERIFY(!ok);

        // Verify stdin/stderr are redirected to /dev/null (avoiding unbounded
        // buffering or pipe deadlock), large stderr writes succeed, and
        // --passphrase is passed so encrypted archives never prompt on /dev/tty.
        const QString noisyBin = dir.filePath("noisy_bin");
        QDir().mkpath(noisyBin);
        const QString argsFile = dir.filePath("bsdtar_args.txt");
        const QString fdsFile = dir.filePath("bsdtar_fds.txt");
        const QString noisyTar = noisyBin + "/bsdtar";
        write(noisyTar,
              "#!/bin/sh\n"
              "fd0=$(readlink /proc/$$/fd/0)\n"
              "fd2=$(readlink /proc/$$/fd/2)\n"
              "printf '%s\\n%s\\n' \"$fd0\" \"$fd2\" > \"" + fdsFile.toUtf8() + "\"\n"
              "printf '%s\\n' \"$@\" > \"" + argsFile.toUtf8() + "\"\n"
              "head -c 131072 /dev/zero | tr '\\0' 'w' >&2\n"
              "printf 'alpha.txt\\nbeta.txt\\n'\n");
        QVERIFY(QFile::setPermissions(noisyTar, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        {
            const auto restorePath = pathAt(noisyBin + ":" + QString::fromLocal8Bit(qgetenv("PATH")));
            QElapsedTimer timer;
            timer.start();
            ok = false;
            const QString listed = Previewer::archiveNames(tar, 500, &ok);
            QVERIFY2(timer.elapsed() < 2000, qPrintable(QString("bsdtar stalled for %1 ms").arg(timer.elapsed())));
            QVERIFY(ok);
            QCOMPARE(listed, QString("alpha.txt\nbeta.txt"));
            const QStringList args = QString::fromUtf8(contents(argsFile)).split('\n', Qt::SkipEmptyParts);
            QVERIFY2(args.contains("--passphrase"), qPrintable(args.join(' ')));
            const QStringList fds = QString::fromUtf8(contents(fdsFile)).split('\n', Qt::SkipEmptyParts);
            QCOMPARE(fds, QStringList({"/dev/null", "/dev/null"}));
        }

        // Mid-flight cancellation kills the running bsdtar process promptly.
        const QString hangBin = dir.filePath("hang_bin");
        QDir().mkpath(hangBin);
        const QString pidFile = dir.filePath("bsdtar.pid");
        const QString hangTar = hangBin + "/bsdtar";
        write(hangTar,
              "#!/bin/sh\n"
              "sleep 300 &\n"
              "echo $! > \"" + pidFile.toUtf8() + "\"\n"
              "wait\n");
        QVERIFY(QFile::setPermissions(hangTar, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        {
            const auto restorePath = pathAt(hangBin + ":" + QString::fromLocal8Bit(qgetenv("PATH")));
            std::atomic<bool> cancel{false};
            bool cancelOk = true;
            QString cancelResult;
            QElapsedTimer stopTimer;
            std::thread worker([&] {
                cancelResult = Previewer::archiveNames(tar, 500, &cancelOk, [&] { return cancel.load(); });
            });
            const auto joinWorker = qScopeGuard([&] {
                cancel.store(true);
                if (worker.joinable())
                    worker.join();
            });
            QTRY_VERIFY(QFile::exists(pidFile) && !contents(pidFile).trimmed().isEmpty());
            const int childPid = QString::fromLatin1(contents(pidFile)).trimmed().toInt();
            QVERIFY(childPid > 0);
            stopTimer.start();
            cancel.store(true);
            worker.join();
            QVERIFY2(stopTimer.elapsed() < 1500, qPrintable(QString("cancel took %1 ms").arg(stopTimer.elapsed())));
            QVERIFY(!cancelOk);
            QVERIFY(cancelResult.isEmpty());
            QTRY_VERIFY(ended(childPid));
        }
    }

    void previewStepsPastAOnePagePdf()
    {
        QTemporaryDir dir;
        for (const char *name : {"one.pdf", "two.pdf"}) {
            QPdfWriter pdf(dir.filePath(name));
            QPainter painter(&pdf);
            if (QByteArray(name) == "two.pdf")
                pdf.newPage();
        }
        write(dir.filePath("z.png"), "z");

        Previewer previewer;
        previewer.connectToFolio(false);
        QSignalSpy reported(&previewer, &Previewer::reported);
        previewer.start(dir.filePath("two.pdf"), false, "name");
        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", &previewer);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent pdf(&engine);
        pdf.setData("import QtQuick.Pdf\nPdfDocument {}\n", QUrl());
        if (pdf.isError())
            QSKIP("Qt PDF isn't installed");
        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewWindow.qml"));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        const auto pages = [&]() -> int {
            auto *view = window->property("view").value<QObject *>();
            for (QObject *child : view ? view->children() : QObjectList())
                if (child->property("pageCount").isValid())
                    return child->property("pageCount").toInt();
            return -1;
        };
        const auto steps = [&] {
            int n = 0;
            for (const QList<QVariant> &line : reported)
                n += line.at(0).toString().startsWith("step ");
            return n;
        };
        // Pages to turn take ↑ and ↓; a single page lets them move on.
        QTRY_COMPARE(pages(), 2);
        QMetaObject::invokeMethod(window.get(), "upDown", Q_ARG(QVariant, 1));
        QCOMPARE(steps(), 0);
        previewer.show(dir.filePath("one.pdf"));
        QTRY_COMPARE(pages(), 1);
        QMetaObject::invokeMethod(window.get(), "upDown", Q_ARG(QVariant, 1));
        QCOMPARE(steps(), 1);
    }

    void previewCopiesSelectedPdfTextFromNonCenterPage()
    {
        QTemporaryDir dir;
        const auto writePdf = [&](const QString &name, const QStringList &pageTexts) {
            QPdfWriter pdf(dir.filePath(name));
            pdf.setResolution(72);
            // Wide aspect so page 0 spans past the viewport midpoint while page 1 is also visible below it.
            pdf.setPageSize(QPageSize(QSizeF(300, 180), QPageSize::Point));
            pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
            QPainter painter(&pdf);
            painter.setFont(QFont("sans-serif", 18));
            for (int i = 0; i < pageTexts.size(); ++i) {
                if (i > 0)
                    pdf.newPage();
                painter.drawText(QRect(20, 20, 260, 140), Qt::AlignCenter, pageTexts.at(i));
            }
        };
        writePdf("two.pdf", {"FirstPageText", "SecondPageText", "ThirdPageText"});
        writePdf("other.pdf", {"OtherPdfText"});

        Previewer previewer([](const QString &) -> QString { return {}; });
        previewer.start(dir.filePath("two.pdf"), false, "name");
        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", &previewer);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent pdf(&engine);
        pdf.setData("import QtQuick.Pdf\nPdfDocument {}\n", QUrl());
        if (pdf.isError())
            QSKIP("Qt PDF isn't installed");

        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewWindow.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        window->resize(680, 620);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        const auto selectionForPage = [&](int page) -> QQuickItem * {
            QQuickItem *found = nullptr;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (!item || found)
                    return;
                if (QByteArray(item->metaObject()->className()).contains("PdfSelection")
                    && item->property("page").toInt() == page) {
                    found = item;
                    return;
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(window->contentItem());
            return found;
        };

        auto *pdfView = qobject_cast<QQuickItem *>(window->property("view").value<QObject *>());
        QVERIFY(pdfView);
        QQuickItem *page0 = nullptr;
        QQuickItem *page1 = nullptr;
        const auto pageContainsViewportMidpoint = [&](QQuickItem *selection) {
            const QPointF midpoint = pdfView->mapToScene(QPointF(pdfView->width() / 2, pdfView->height() / 2));
            const QRectF rect(selection->mapToScene(QPointF(0, 0)), QSizeF(selection->width(), selection->height()));
            return rect.contains(midpoint);
        };
        QTRY_VERIFY((page0 = selectionForPage(0)) != nullptr
                    && (page1 = selectionForPage(1)) != nullptr
                    && pageContainsViewportMidpoint(page0)
                    && !pageContainsViewportMidpoint(page1));

        // Focus page 0 (as a touchscreen tap does) with an earlier selection, then select on
        // the non-center second page: selecting page 1 clears page 0's highlight, Ctrl+C copies
        // page 1's selection, and Qt's focused PdfSelection keyReleaseEvent must not overwrite
        // or clear the clipboard while page 0 keeps keyboard focus.
        page0->forceActiveFocus();
        QVERIFY(page0->hasActiveFocus());
        QVERIFY(QMetaObject::invokeMethod(page0, "selectAll"));
        QTRY_VERIFY(page0->property("text").toString().contains("FirstPageText"));
        QVERIFY(QMetaObject::invokeMethod(page1, "selectAll"));
        QTRY_VERIFY(page1->property("text").toString().contains("SecondPageText"));
        QTRY_VERIFY(page0->property("text").toString().isEmpty());

        auto *clipboard = QGuiApplication::clipboard();
        clipboard->setText("before pdf copy");
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY2(clipboard->text().contains("SecondPageText"), qPrintable(clipboard->text()));
        QVERIFY(!clipboard->text().contains("FirstPageText"));
        QVERIFY(page0->hasActiveFocus());

        // Clearing the active selection on page 1 leaves no highlighted text and Ctrl+C leaves the clipboard alone.
        QVERIFY(QMetaObject::invokeMethod(page1, "clear"));
        QTRY_VERIFY(page1->property("text").toString().isEmpty());
        QVERIFY(page0->property("text").toString().isEmpty());
        clipboard->setText("after clearing active selection");
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(clipboard->text(), QString("after clearing active selection"));
        QVERIFY(page0->hasActiveFocus());

        // Jumping away so the selected page is off-screen must not copy its stale selection.
        QVERIFY(QMetaObject::invokeMethod(page0, "selectAll"));
        QTRY_VERIFY(page0->property("text").toString().contains("FirstPageText"));
        QVERIFY(QMetaObject::invokeMethod(pdfView, "page", Q_ARG(QVariant, 2)));
        const auto pageVisible = [&](int page) {
            auto *sel = selectionForPage(page);
            if (!sel || !sel->isVisible())
                return false;
            const QRectF bounds(sel->mapToItem(pdfView, QPointF(0, 0)), QSizeF(sel->width(), sel->height()));
            return bounds.intersects(QRectF(0, 0, pdfView->width(), pdfView->height()));
        };
        QTRY_VERIFY(!pageVisible(0) && pageVisible(2));
        clipboard->setText("before offscreen copy");
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(clipboard->text(), QString("before offscreen copy"));

        // Switching to another PDF clears an active copyable selection so Ctrl+C leaves the clipboard alone.
        auto *page2 = selectionForPage(2);
        QVERIFY(page2);
        QVERIFY(QMetaObject::invokeMethod(page2, "selectAll"));
        QTRY_VERIFY(page2->property("text").toString().contains("ThirdPageText"));
        clipboard->setText("before switch copy");
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY2(clipboard->text().contains("ThirdPageText"), qPrintable(clipboard->text()));

        clipboard->setText("after switch");
        previewer.show(dir.filePath("other.pdf"));
        const auto pageCount = [&]() -> int {
            for (QObject *child : pdfView->children())
                if (child->property("pageCount").isValid())
                    return child->property("pageCount").toInt();
            return -1;
        };
        QTRY_VERIFY(previewer.url().endsWith("other.pdf") && pageCount() == 1 && pageVisible(0));
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(clipboard->text(), QString("after switch"));

        // Selecting identical text on two visible pages tracks the second delegate (clearing the
        // first) even though view.selectedText does not change, so Ctrl+C still copies page 1.
        writePdf("same.pdf", {"IdenticalText", "IdenticalText"});
        previewer.show(dir.filePath("same.pdf"));
        QQuickItem *same0 = nullptr;
        QQuickItem *same1 = nullptr;
        QTRY_VERIFY(previewer.url().endsWith("same.pdf") && pageCount() == 2
                    && (same0 = selectionForPage(0)) != nullptr
                    && (same1 = selectionForPage(1)) != nullptr
                    && pageVisible(0) && pageVisible(1));
        QVERIFY(QMetaObject::invokeMethod(same0, "selectAll"));
        QTRY_VERIFY(same0->property("text").toString().contains("IdenticalText"));
        QVERIFY(QMetaObject::invokeMethod(same1, "selectAll"));
        QTRY_VERIFY(same1->property("text").toString().contains("IdenticalText"));
        QTRY_VERIFY(same0->property("text").toString().isEmpty());
        clipboard->setText("before identical copy");
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY2(clipboard->text().contains("IdenticalText"), qPrintable(clipboard->text()));
    }

    void picturesShowWholeAtTheirOwnAspectRatio()
    {
        // A wide banner, a tall shot, and a square icon each show whole at
        // their own aspect ratio in both grid tiles and list rows, with no
        // cropped edges and no blurred backdrop behind them.
        QTemporaryDir home;
        struct Case { QString name; QSize size; };
        const QList<Case> cases{{"banner.png", {400, 100}}, {"tall.png", {60, 240}}, {"icon.png", {48, 48}}};
        for (const Case &c : cases) {
            QImage image(c.size, QImage::Format_RGB32);
            image.fill(Qt::green);
            QVERIFY(image.save(home.filePath(c.name)));
        }
        Theme theme(home.filePath("theme"));
        Backend backend(home.path());
        FileOps fileOps;
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        QQmlComponent tileComp(&engine);
        tileComp.setData("import QtQuick\n"
                         "FileTile {\n"
                         "    width: 168; height: 192\n"
                         "    function all(item) { return Array.from(item.children).reduce((found, child) => found.concat(all(child)), [item]) }\n"
                         "    function picture() { return all(this).find(item => item.asynchronous === true) }\n"
                         "    function status() { return picture().status }\n"
                         "    function layout() {\n"
                         "        const p = picture(), box = p.parent\n"
                         "        const backdrop = all(this).find(item => item.objectName === 'pictureBackdrop')\n"
                         "        return [!backdrop, p.width, p.height, box.width, box.height,\n"
                         "                p.x >= -0.01 && p.y >= -0.01 && p.x + p.width <= box.width + 0.01 && p.y + p.height <= box.height + 0.01]\n"
                         "    }\n"
                         "}\n",
                         QUrl::fromLocalFile(sourceFolder() + "/TilePictureWholeTest.qml"));
        for (const Case &c : cases) {
            const QString path = home.filePath(c.name);
            std::unique_ptr<QObject> tile(tileComp.createWithInitialProperties(
                {{"index", 0}, {"name", c.name}, {"path", path}, {"isDir", false}, {"kind", "image"},
                 {"mime", "image/png"}, {"extension", "PNG"}, {"itemCount", -1}, {"icon", QString()},
                 {"size", 1}, {"modified", QFileInfo(path).lastModified()}, {"selected", false}}));
            QVERIFY2(tile, qPrintable(tileComp.errorString()));
            const auto said = [&](const char *function) {
                QVariant result;
                QMetaObject::invokeMethod(tile.get(), function, Q_RETURN_ARG(QVariant, result));
                return result;
            };
            QTRY_COMPARE_WITH_TIMEOUT(said("status").toInt(), 1, 5000);
            const QVariantList layout = said("layout").toList();
            QVERIFY2(layout.at(0).toBool(), "No blur backdrop should exist");
            const qreal pw = layout.at(1).toReal();
            const qreal ph = layout.at(2).toReal();
            const qreal expectedRatio = qreal(c.size.width()) / qreal(c.size.height());
            QVERIFY2(qAbs((pw / ph) - expectedRatio) < 0.02, qPrintable(c.name));
            QVERIFY2(layout.at(5).toBool(), qPrintable(c.name));
        }

        QQmlComponent rowComp(&engine);
        rowComp.setData("import QtQuick\n"
                        "FileRow {\n"
                        "    width: 300\n"
                        "    function all(item) { return Array.from(item.children).reduce((found, child) => found.concat(all(child)), [item]) }\n"
                        "    function picture() { return all(this).find(item => item.asynchronous === true) }\n"
                        "    function status() { return picture().status }\n"
                        "    function size() { const p = picture(); return [p.width, p.height, p.parent.width, p.parent.height] }\n"
                        "}\n",
                        QUrl::fromLocalFile(sourceFolder() + "/RowPictureWholeTest.qml"));
        const QString bannerPath = home.filePath("banner.png");
        std::unique_ptr<QObject> row(rowComp.createWithInitialProperties(
            {{"index", 0}, {"name", "banner.png"}, {"path", bannerPath}, {"isDir", false}, {"kind", "image"},
             {"mime", "image/png"}, {"extension", "PNG"}, {"itemCount", -1}, {"icon", QString()},
             {"size", 1}, {"modified", QFileInfo(bannerPath).lastModified()}, {"selected", false},
             {"depth", 0}, {"expanded", false}}));
        QVERIFY2(row, qPrintable(rowComp.errorString()));
        const auto rowSaid = [&](const char *function) {
            QVariant result;
            QMetaObject::invokeMethod(row.get(), function, Q_RETURN_ARG(QVariant, result));
            return result;
        };
        QTRY_COMPARE_WITH_TIMEOUT(rowSaid("status").toInt(), 1, 5000);
        const QVariantList rowSize = rowSaid("size").toList();
        const qreal rw = rowSize.at(0).toReal(), rh = rowSize.at(1).toReal();
        QVERIFY(qAbs((rw / rh) - 4.0) < 0.02);
        QCOMPARE(rw, rowSize.at(2).toReal());
        QVERIFY(rh < rowSize.at(3).toReal());
    }

    void tileMakesItsPlayMarkOnlyForAVideoWithAFrame()
    {
        // The play mark is made for a video whose frame is shown, and no other tile carries its items.
        QTemporaryDir home;
        const QString clip = home.filePath("clip.mp4"), bare = home.filePath("bare.mp4");
        const QString photo = home.filePath("photo.png"), other = home.filePath("notes.bin");
        for (const QString &file : {clip, bare, other})
            write(file, "x");
        QVERIFY(QImage(64, 32, QImage::Format_RGB32).save(photo));
        // A frame another program left in the cache: nothing here makes one from a video.
        QImage frame(256, 144, QImage::Format_RGB32);
        frame.fill(Qt::blue);
        frame.setText("Thumb::MTime", QString::number(QFileInfo(clip).lastModified().toSecsSinceEpoch()));
        QVERIFY(QDir().mkpath(home.filePath("cache/large")));
        QVERIFY(frame.save(home.filePath("cache/large/" + Thumbnails::cacheKey(clip))));

        Theme theme(home.filePath("theme"));
        Backend backend(home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "FileTile {\n"
                          "    width: 168; height: 192\n"
                          "    function all(item) { return Array.from(item.children).reduce((found, child) => found.concat(all(child)), [item]) }\n"
                          "    function picture() { return all(this).find(item => item.asynchronous === true).status }\n"
                          "    function marks() {\n"
                          "        const glyphs = all(this).filter(item => item.name === 'play' && item.size === 16)\n"
                          "        if (glyphs.length !== 1) return String(glyphs.length)\n"
                          "        const mark = glyphs[0].parent, middle = mark.mapToItem(this, mark.width / 2, mark.height / 2)\n"
                          "        return '1 ' + mark.width + 'x' + mark.height + ' at ' + middle.x + ',' + middle.y + (mark.visible ? '' : ' hidden')\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/TilePlayMarkTest.qml"));
        const auto tileOf = [&](const QString &path, const QString &kind, const QString &mime) {
            return std::unique_ptr<QObject>(component.createWithInitialProperties(
                {{"index", 0}, {"name", QFileInfo(path).fileName()}, {"path", path}, {"isDir", false}, {"kind", kind},
                 {"mime", mime}, {"extension", QFileInfo(path).suffix().toUpper()}, {"itemCount", -1}, {"icon", QString()},
                 {"size", 1}, {"modified", QFileInfo(path).lastModified()}, {"selected", false}}));
        };
        const auto said = [](QObject *tile, const char *function) {
            QVariant result;
            QMetaObject::invokeMethod(tile, function, Q_RETURN_ARG(QVariant, result));
            return result;
        };
        // The art is 128 by 92, 18 down from the tile's top and centered in its 168: the mark sits in the art's middle.
        const QString shown = "1 30x30 at 84,64";
        struct Case { QString path, kind, mime; int status; QString marks; };
        const QList<Case> cases{{clip, "video", "video/mp4", 1, shown}, {bare, "video", "video/mp4", 3, "0"},
                                {photo, "image", "image/png", 1, "0"}, {other, "other", "application/octet-stream", 3, "0"}};
        for (const Case &c : cases) {
            const auto tile = tileOf(c.path, c.kind, c.mime);
            QVERIFY2(tile, qPrintable(component.errorString()));
            // Image.Ready is 1 and Image.Error 3: the picture is shown, or there is none to show.
            QTRY_COMPARE_WITH_TIMEOUT(said(tile.get(), "picture").toInt(), c.status, 5000);
            QTRY_COMPARE(said(tile.get(), "marks").toString(), c.marks);
        }
    }

    void previewWindowClipsViewerUnderTitleBar()
    {
        QTemporaryDir dir;
        write(dir.filePath("note.txt"), "hello\n");
        Translator translator(dir.filePath("language"), dir.path());
        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"));
        Previewer previewer;
        previewer.start(dir.filePath("note.txt"), false, "name");
        QmlTestHost host(&thumbnails, false);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("previewer", &previewer);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);
        // The viewer container holding inlineView and externalView must clip so
        // PDFs and media cannot paint over the top bar (#171).
        auto *view = window->property("view").value<QQuickItem *>();
        QVERIFY(view);
        QQuickItem *loader = view->parentItem();
        QVERIFY(loader);
        QQuickItem *container = loader->parentItem();
        QVERIFY(container);
        QVERIFY(container->clip());
    }

    void previewPaneSwapsImagesWithoutBlankFlashOrLayoutJump()
    {
        QTemporaryDir dir;
        const QString a = dir.filePath("a.png"), b = dir.filePath("b.png");
        QImage imgA(320, 240, QImage::Format_RGB32);
        imgA.fill(Qt::red);
        QVERIFY(imgA.save(a, "PNG"));
        QImage imgB(400, 300, QImage::Format_RGB32);
        imgB.fill(Qt::blue);
        QVERIFY(imgB.save(b, "PNG"));

        const auto makeItem = [](const QString &p) {
            const QFileInfo info(p);
            return QVariantMap{{"path", p}, {"name", info.fileName()}, {"isDir", false}, {"kind", "image"},
                               {"mime", "image/png"}, {"size", info.size()}, {"modified", info.lastModified()}};
        };

        // Backend::describe() caches recent file metadata so revisiting an image
        // never flashes an empty details map.
        Backend backend(dir.path());
        const QVariantMap itemA = makeItem(a), itemB = makeItem(b);
        backend.describe(itemA);
        QVERIFY(backend.describing());
        QTRY_COMPARE(backend.details().value("width").toInt(), 320);
        QVERIFY(!backend.describing());

        backend.describe(itemB);
        QTRY_COMPARE(backend.details().value("width").toInt(), 400);

        // Switching back to A populates dimensions synchronously from cache.
        backend.describe(itemA);
        QCOMPARE(backend.details().value("width").toInt(), 320);
        QCOMPARE(backend.details().value("height").toInt(), 240);
        QVERIFY(!backend.describing());

        // Switching between A and B in PreviewPane keeps a sharp image visible
        // (no blank flash) and keeps the Open button inside the pane bounds.
        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"));
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", ""}});
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", dir.path()}});
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewPane.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));

        QQmlComponent hostComp(&engine);
        hostComp.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 500; height: 700; visible: true
                property var currentItem: ({})
                QtObject {
                    id: mockPane
                    property var current: win.currentItem
                    property bool inTrash: false
                    property int currentIndex: 0
                    property var paneBackend: backend
                    property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [{ name: "Viewer", id: "v", isDefault: true }, { name: "Other", id: "o", isDefault: false }] }
                        function defaultAppName() { return "Viewer" }
                    }
                }
                Loader {
                    id: loader
                    objectName: "loader"
                    anchors.fill: parent
                    source: "qrc:/FolioUI/PreviewPane.qml"
                    onLoaded: item.folderPane = mockPane
                }
            }
        )", QUrl("file:///PreviewPaneSwapTest.qml"));
        QVERIFY2(hostComp.isReady(), qPrintable(hostComp.errorString()));
        std::unique_ptr<QObject> root(hostComp.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *loader = window->findChild<QQuickItem *>("loader");
        QVERIFY(loader);
        auto *pane = loader->property("item").value<QQuickItem *>();
        QVERIFY(pane);

        root->setProperty("currentItem", itemA);
        const auto visibleSharpSources = [&] {
            QStringList sources;
            for (QQuickItem *child : pane->findChildren<QQuickItem *>()) {
                if (child->inherits("QQuickImage") && child->isVisible()
                    && child->property("source").toUrl().toString().contains("/sharp/"))
                    sources << child->property("source").toUrl().toString();
            }
            return sources;
        };
        QQuickItem *openBtn = nullptr;
        for (QQuickItem *child : pane->findChildren<QQuickItem *>()) {
            if (child->inherits("QQuickAbstractButton") && child->property("text").toString().contains("Viewer")) {
                openBtn = child;
                break;
            }
        }
        QVERIFY(openBtn);
        const auto buttonY = [&] { return openBtn->mapToItem(pane, QPointF(0, 0)).y(); };

        QTRY_VERIFY(visibleSharpSources().size() == 1 && visibleSharpSources().first().contains("a.png"));
        QTRY_COMPARE(backend.details().value("width").toInt(), 320);
        const qreal settledButtonY = buttonY();

        // Switch to B, verify B's own sharp image actually appears and the Open
        // button doesn't jump vertically while details update.
        root->setProperty("currentItem", itemB);
        QTRY_VERIFY(visibleSharpSources().size() == 1 && visibleSharpSources().first().contains("b.png"));
        QTRY_COMPARE(backend.details().value("width").toInt(), 400);
        QCOMPARE(buttonY(), settledButtonY);

        // Switch back to A: A's sharp image swaps in synchronously (0-frame
        // swap, no blank flash) and the Open button stays in place inside bounds.
        root->setProperty("currentItem", itemA);
        QCOMPARE(visibleSharpSources().size(), 1);
        QVERIFY(visibleSharpSources().first().contains("a.png"));
        QCOMPARE(buttonY(), settledButtonY);
        const QPointF bottomRight = openBtn->mapToItem(pane, QPointF(openBtn->width(), openBtn->height()));
        QVERIFY2(bottomRight.y() <= pane->height(),
                 qPrintable(QString("openButton bottom %1 exceeds pane height %2").arg(bottomRight.y()).arg(pane->height())));
    }

    void expandedFileTypeGlyphsAreDistinctAndCrisp()
    {
        QTemporaryDir dir;
        // Fake hyprctl that reports configurable corner rounding so we verify
        // both square (radius 0) and rounded (radius > 0) glyph paths.
        const QString hyprctl = dir.filePath("hyprctl");
        const auto runWithRadius = [&](int radius, QHash<QString, QString> &paths) {
            write(hyprctl, QString("#!/bin/sh\nprintf '{\"int\":%1}\\n'\n").arg(radius).toUtf8());
            QVERIFY(QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            Theme theme(dir.filePath("theme"), nullptr, hyprctl);
            if (radius > 0)
                QTRY_COMPARE(theme.radius(), radius);
            QQmlEngine engine;
            engine.rootContext()->setContextProperty("theme", &theme);
            QQmlComponent comp(&engine, QUrl("qrc:/FolioUI/Glyph.qml"));
            QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
            const auto pathFor = [&](const QString &name) -> QString {
                std::unique_ptr<QObject> obj(comp.createWithInitialProperties({{"name", name}}));
                if (!obj)
                    return {};
                return obj->property("path").toString();
            };
            const QString fallback = pathFor("file");
            QVERIFY(!fallback.isEmpty());
            const QStringList expanded{"archive", "disc", "code", "spreadsheet", "presentation",
                                       "font", "database", "package", "executable"};
            for (const QString &name : expanded) {
                const QString path = pathFor(name);
                QVERIFY2(!path.isEmpty(), qPrintable(name));
                QVERIFY2(path != fallback, qPrintable(name + " fell back to file path"));
                QVERIFY2(!paths.values().contains(path), qPrintable(name + " duplicated another glyph path"));
                paths.insert(name, path);
            }
        };
        QHash<QString, QString> square, rounded;
        runWithRadius(0, square);
        runWithRadius(8, rounded);
        QVERIFY(!QTest::currentTestFailed());
        // Box-based glyphs round their corners with the theme.
        for (const char *boxed : {"archive", "spreadsheet", "presentation", "executable"})
            QVERIFY2(square.value(boxed) != rounded.value(boxed), qPrintable(QString(boxed) + " did not follow theme.radius"));
    }

    void viewsResolveExpandedFileTypeIconsAndCodePreviews()
    {
        QTemporaryDir dir;
        const QString pyFile = dir.filePath("app.py");
        const QString csvFile = dir.filePath("data.csv");
        const QString isoFile = dir.filePath("ubuntu.iso");
        const QString zipFile = dir.filePath("bundle.zip");
        const QString debFile = dir.filePath("pkg.deb");
        const QString ttfFile = dir.filePath("mono.ttf");
        const QString dbFile = dir.filePath("store.sqlite3");
        const QString pptxFile = dir.filePath("deck.pptx");
        const QString xlsxFile = dir.filePath("sheet.xlsx");
        const QString docxFile = dir.filePath("doc.docx");
        const QString binFile = dir.filePath("tool");
        write(pyFile, "def hello():\n    return 'world'\n");
        write(csvFile, "name,value\nalpha,42\n");
        for (const QString &f : {isoFile, zipFile, debFile, ttfFile, dbFile, pptxFile, xlsxFile, docxFile, binFile})
            write(f, "x");

        // ISO still burns and lists as an archive, without offering Extract on open.
        FileOps fileOps;
        QVERIFY(fileOps.canBurn(isoFile));
        QVERIFY(!fileOps.canExtract({isoFile}));
        QVERIFY(Previewer::listsArchive("application/vnd.efi.iso"));
        QVERIFY(Previewer::listsArchive("application/x-iso9660-image"));
        QCOMPARE(Previewer::viewerFor("application/vnd.efi.iso", false), QString("archive"));
        QCOMPARE(Previewer::viewerFor("text/x-python", false), QString("text"));
        QCOMPARE(Previewer::viewerFor("text/csv", false), QString("text"));

        Theme theme(dir.filePath("theme"));
        Backend backend(dir.path());
        Places places(dir.path());
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("chooser", false);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", "en_US"}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        // 1. FileRow resolves the right glyph for every expanded kind and skips thumbnails for code.
        QQmlComponent rowComp(&engine);
        rowComp.setData("import QtQuick\nFileRow { width: 400; height: 32 }\n",
                        QUrl::fromLocalFile(sourceFolder() + "/RowIconTest.qml"));
        QVERIFY2(rowComp.isReady(), qPrintable(rowComp.errorString()));
        struct Case { QString path, kind, mime, ext, glyph; bool symbolCard; bool textPage; bool listed; };
        const QList<Case> cases{
            {zipFile,  "archive",      "application/zip", "ZIP", "archive", true, false, true},
            {isoFile,  "disc",         "application/vnd.efi.iso", "ISO", "disc", false, false, true},
            {pyFile,   "code",         "text/x-python", "PY", "code", false, true, true},
            {csvFile,  "spreadsheet",  "text/csv", "CSV", "spreadsheet", false, true, true},
            {xlsxFile, "spreadsheet",  "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "XLSX", "spreadsheet", true, false, false},
            {pptxFile, "presentation", "application/vnd.openxmlformats-officedocument.presentationml.presentation", "PPTX", "presentation", true, false, false},
            {docxFile, "document",     "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "DOCX", "documents", false, false, false},
            {ttfFile,  "font",         "font/ttf", "TTF", "font", true, false, false},
            {dbFile,   "database",     "application/vnd.sqlite3", "SQLITE3", "database", true, false, false},
            {debFile,  "package",      "application/vnd.debian.binary-package", "DEB", "package", true, false, false},
            {binFile,  "executable",   "application/x-executable", "", "executable", true, false, false},
        };
        for (const Case &c : cases) {
            std::unique_ptr<QObject> row(rowComp.createWithInitialProperties({
                {"index", 0}, {"name", QFileInfo(c.path).fileName()}, {"path", c.path}, {"isDir", false},
                {"kind", c.kind}, {"mime", c.mime}, {"extension", c.ext}, {"size", 10},
                {"modified", QFileInfo(c.path).lastModified()}, {"itemCount", -1}, {"icon", QString()},
                {"selected", false}, {"depth", 0}, {"expanded", false},
            }));
            QVERIFY2(row, qPrintable(rowComp.errorString()));
            QCOMPARE(row->property("glyph").toString(), c.glyph);
            if (c.textPage) {
                QQuickItem *img = nullptr;
                for (QQuickItem *child : row->findChildren<QQuickItem *>()) {
                    if (child->inherits("QQuickImage")) { img = child; break; }
                }
                QVERIFY(img);
                QVERIFY(img->property("source").toUrl().isEmpty());
            }
        }

        // 2. FileTile uses discArt for disc, symbolArt with the right glyph for non-document kinds,
        //    and Format.page() text-page thumbnails for code and CSV.
        QQmlComponent tileComp(&engine);
        tileComp.setData("import QtQuick\nFileTile { width: 168; height: 192 }\n",
                         QUrl::fromLocalFile(sourceFolder() + "/TileIconTest.qml"));
        QVERIFY2(tileComp.isReady(), qPrintable(tileComp.errorString()));
        const auto makeTile = [&](const Case &c) {
            return std::unique_ptr<QObject>(tileComp.createWithInitialProperties({
                {"index", 0}, {"name", QFileInfo(c.path).fileName()}, {"path", c.path}, {"isDir", false},
                {"kind", c.kind}, {"mime", c.mime}, {"extension", c.ext}, {"size", 10},
                {"modified", QFileInfo(c.path).lastModified()}, {"itemCount", -1}, {"icon", QString()},
                {"selected", false}, {"current", true},
            }));
        };
        for (const Case &c : cases) {
            const auto tile = makeTile(c);
            QVERIFY(tile);
            if (c.kind == "disc") {
                QVERIFY(tile->findChild<QObject *>("discStandIn") != nullptr);
                // Selection frame around the disc is circular (radius == width / 2).
                QObject *frame = tile->findChild<QObject *>("selectionFrame");
                QVERIFY(frame);
                QCOMPARE(frame->property("radius").toReal(), frame->property("width").toReal() / 2.0);
            } else if (c.textPage) {
                QQuickItem *img = nullptr;
                for (QQuickItem *child : tile->findChildren<QQuickItem *>()) {
                    if (child->inherits("QQuickImage")) { img = child; break; }
                }
                QVERIFY(img);
                QVERIFY(img->property("source").toUrl().toString().startsWith("image://thumb/page/"));
                QVERIFY(tile->findChild<QObject *>("symbolStandIn") == nullptr);
            } else if (c.symbolCard) {
                QObject *standIn = tile->findChild<QObject *>("symbolStandIn");
                QVERIFY2(standIn != nullptr, qPrintable(c.kind + " missing symbolStandIn"));
                bool foundGlyph = false;
                for (QQuickItem *child : standIn->findChildren<QQuickItem *>()) {
                    if (child->property("name").toString() == c.glyph) {
                        foundGlyph = true;
                        break;
                    }
                }
                QVERIFY2(foundGlyph, qPrintable(c.kind + " symbolStandIn missing glyph " + c.glyph));
            }
        }

        // 3. Backend::describe() and PreviewPane still preview code and CSV as text,
        //    and resolve the matching hero glyph for non-listed file types.
        backend.describe({{"path", pyFile}, {"kind", "code"}, {"mime", "text/x-python"},
                          {"modified", QFileInfo(pyFile).lastModified()}, {"size", QFileInfo(pyFile).size()}});
        QTRY_VERIFY(backend.details().value("text").toString().contains("def hello()"));

        backend.describe({{"path", csvFile}, {"kind", "spreadsheet"}, {"mime", "text/csv"},
                          {"modified", QFileInfo(csvFile).lastModified()}, {"size", QFileInfo(csvFile).size()}});
        QTRY_VERIFY(backend.details().value("text").toString().contains("alpha,42"));

        // Both empty and non-empty extension-classified files (e.g. .zig) keep
        // their specific kind in Previewer after content sniffing.
        const QString emptyZig = dir.filePath("empty.zig");
        const QString mainZig = dir.filePath("main.zig");
        write(emptyZig, "");
        write(mainZig, "const x = 1;\n");
        Previewer previewer;
        previewer.start(emptyZig, false, "name");
        QTRY_VERIFY(!previewer.readingText());
        QCOMPARE(previewer.item().value("kind").toString(), QString("code"));
        previewer.show(mainZig);
        QTRY_VERIFY(!previewer.readingText());
        QCOMPARE(previewer.viewer(), QString("text"));
        QCOMPARE(previewer.item().value("kind").toString(), QString("code"));

        QQmlComponent paneComp(&engine);
        paneComp.setData(R"(
            import QtQuick
            Item {
                width: 420; height: 500
                property var currentItem: ({})
                property var fakePane: ({ current: currentItem, inTrash: false, paneBackend: backend, paneFileOps: fileOps })
                PreviewPane {
                    id: pane
                    objectName: "pane"
                    anchors.fill: parent
                    folderPane: parent.fakePane
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/PreviewPaneGlyphTest.qml"));
        QVERIFY2(paneComp.isReady(), qPrintable(paneComp.errorString()));
        std::unique_ptr<QObject> host(paneComp.create());
        QVERIFY(host);
        QObject *pane = host->findChild<QObject *>("pane");
        QVERIFY(pane);

        // Code and CSV are listed as text in PreviewPane.
        host->setProperty("currentItem", QVariantMap{{"name", "app.py"}, {"path", pyFile}, {"isDir", false},
                                                     {"kind", "code"}, {"mime", "text/x-python"}, {"extension", "PY"},
                                                     {"size", 32}, {"modified", QFileInfo(pyFile).lastModified()}});
        QCOMPARE(pane->property("listed").toBool(), true);
        host->setProperty("currentItem", QVariantMap{{"name", "data.csv"}, {"path", csvFile}, {"isDir", false},
                                                     {"kind", "spreadsheet"}, {"mime", "text/csv"}, {"extension", "CSV"},
                                                     {"size", 20}, {"modified", QFileInfo(csvFile).lastModified()}});
        QCOMPARE(pane->property("listed").toBool(), true);

        // Every file type resolves its matching hero Glyph in PreviewPane.
        QObject *hero = pane->findChild<QObject *>("heroGlyph");
        QVERIFY(hero);
        for (const Case &c : cases) {
            host->setProperty("currentItem", QVariantMap{{"name", QFileInfo(c.path).fileName()}, {"path", c.path},
                                                         {"isDir", false}, {"kind", c.kind}, {"mime", c.mime},
                                                         {"extension", c.ext}, {"size", 10},
                                                         {"modified", QFileInfo(c.path).lastModified()}});
            QCOMPARE(pane->property("listed").toBool(), c.listed);
            QCOMPARE(hero->property("name").toString(), c.glyph);
        }
    }

    void previewWindowHelpOverlayGatesShortcuts()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        write(dir.filePath("a.txt"), "alpha\n");
        write(dir.filePath("b.txt"), "bravo\n");
        write(dir.filePath("c.txt"), "charlie\n");

        QStringList opened;
        Previewer previewer([&](const QString &path) { opened << path; return QString(); });
        previewer.start(dir.filePath("b.txt"), false, "name");
        QTRY_COMPARE(previewer.viewer(), QString("text"));
        QTRY_COMPARE(previewer.count(), 3);
        QTRY_COMPARE(previewer.index(), 1);

        Theme theme(dir.filePath("theme"));
        Translator translator(dir.filePath("language"), dir.path());
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QmlTestHost host(&thumbnails, false);
        QSignalSpy quitSpy(&host.engine, &QQmlEngine::quit);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("previewer", &previewer);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")), qPrintable(host.lastError));

        QQuickWindow *window = host.window;
        QVERIFY(window);
        // Short window so HelpOverlay's Flickable overflows and can scroll.
        window->setMinimumHeight(220);
        window->resize(520, 240);
        window->show();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Open HelpOverlay via `?`.
        QTest::keyClick(window, Qt::Key_Question);
        QTRY_VERIFY(window->property("helpVisible").toBool());

        // Find the Flickable parented under HelpOverlay itself (not textView's).
        QQuickItem *helpFlick = nullptr;
        QTRY_VERIFY(([&] {
            for (QQuickItem *item : window->findChildren<QQuickItem *>()) {
                if (!QString::fromLatin1(item->metaObject()->className()).startsWith("HelpOverlay"))
                    continue;
                for (QQuickItem *child : item->findChildren<QQuickItem *>()) {
                    if (child->inherits("QQuickFlickable")
                        && child->property("contentHeight").toReal() > child->height() + 10) {
                        helpFlick = child;
                        return true;
                    }
                }
            }
            return false;
        }()));
        QCOMPARE(helpFlick->property("contentY").toReal(), 0.0);

        // Arrows, PageDown, Return, and thumb buttons must NOT step items or
        // open the file behind HelpOverlay; Down / PageDown scroll HelpOverlay.
        QTest::keyClick(window, Qt::Key_Right);
        QCoreApplication::processEvents();
        QCOMPARE(previewer.index(), 1);

        QTest::keyClick(window, Qt::Key_Left);
        QCoreApplication::processEvents();
        QCOMPARE(previewer.index(), 1);

        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Enter);
        QCoreApplication::processEvents();
        QCOMPARE(previewer.index(), 1);
        QVERIFY(opened.isEmpty());

        QTest::mouseClick(window, Qt::BackButton, Qt::NoModifier, QPoint(window->width() / 2, window->height() / 2));
        QCoreApplication::processEvents();
        QCOMPARE(previewer.index(), 1);

        QTest::keyClick(window, Qt::Key_Down);
        QCoreApplication::processEvents();
        const qreal afterDown = helpFlick->property("contentY").toReal();
        QVERIFY2(afterDown > 0.0, "Down should scroll HelpOverlay instead of being preempted by PreviewWindow");
        QCOMPARE(previewer.index(), 1);

        const qreal maxScrollY = helpFlick->property("contentHeight").toReal() - helpFlick->height();
        QVERIFY2(afterDown < maxScrollY, "HelpOverlay must have remaining scroll room before testing PageDown");
        QTest::keyClick(window, Qt::Key_PageDown);
        QTRY_VERIFY2(helpFlick->property("contentY").toReal() > afterDown, "PageDown should scroll HelpOverlay further");
        QCOMPARE(previewer.index(), 1);

        // Escape dismisses HelpOverlay without quitting the preview window.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!window->property("helpVisible").toBool());
        QCOMPARE(quitSpy.count(), 0);

        // Once HelpOverlay is closed, navigation shortcuts work normally again.
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(previewer.index(), 2);

        window->close();
    }

    void describeSniffsExtensionlessMediaAndRepairedSymlinks()
    {
        QTemporaryDir dir;
        const QString unnamed = "application/octet-stream";

        // Extensionless PNG and extensionless plain text.
        const QString photo = dir.filePath("photo");
        QImage img(64, 48, QImage::Format_RGB32);
        img.fill(Qt::green);
        QVERIFY(img.save(photo, "PNG"));

        const QString notes = dir.filePath("notes");
        write(notes, "hello\nworld");

        // Non-empty .zig file should keep kind == "code" when sniffed as text/plain.
        const QString zig = dir.filePath("main.zig");
        write(zig, "pub fn main() void {}\n");

        // Broken symlinks whose targets later appear: CSV (requires resolvedMime for readsAsText) and PNG.
        const QString csvTarget = dir.filePath("later.csv");
        const QString csvLink = dir.filePath("repaired.csv");
        QVERIFY(QFile::link(csvTarget, csvLink));
        const FolderModel::Entry staleCsv = FolderModel::entryFor(QFileInfo(csvLink), QMimeDatabase());
        QCOMPARE(staleCsv.kind, QString("broken"));
        QCOMPARE(staleCsv.mime, QString("inode/symlink"));

        const QString pngTarget = dir.filePath("later.png");
        const QString pngLink = dir.filePath("repaired.png");
        QVERIFY(QFile::link(pngTarget, pngLink));
        const FolderModel::Entry stalePng = FolderModel::entryFor(QFileInfo(pngLink), QMimeDatabase());
        QCOMPARE(stalePng.kind, QString("broken"));
        QCOMPARE(stalePng.mime, QString("inode/symlink"));

        Backend backend(dir.path());

        // 1. Extensionless PNG gets kind == "image", mime == "image/png", and dimensions.
        backend.describe({{"path", photo}, {"kind", "other"}, {"mime", unnamed}});
        QTRY_COMPARE(backend.details().value("kind").toString(), QString("image"));
        QCOMPARE(backend.details().value("mime").toString(), QString("image/png"));
        QCOMPARE(backend.details().value("width").toInt(), 64);
        QCOMPARE(backend.details().value("height").toInt(), 48);

        // 2. Extensionless plain text gets kind == "text", mime == "text/plain", and text preview.
        backend.describe({{"path", notes}, {"kind", "other"}, {"mime", unnamed}});
        QTRY_COMPARE(backend.details().value("kind").toString(), QString("text"));
        QCOMPARE(backend.details().value("mime").toString(), QString("text/plain"));
        QCOMPARE(backend.details().value("text").toString(), QString("hello\nworld"));

        // 3. Non-empty .zig file preserves extension-derived kind == "code" and reads text.
        const FolderModel::Entry zigEntry = FolderModel::entryFor(QFileInfo(zig), QMimeDatabase());
        QCOMPARE(zigEntry.kind, QString("code"));
        backend.describe(FolderModel::toMap(zigEntry));
        QTRY_COMPARE(backend.details().value("text").toString(), QString("pub fn main() void {}\n"));
        QCOMPARE(backend.details().value("kind").toString(), QString("code"));
        QCOMPARE(backend.details().value("mime").toString(), QString("text/plain"));

        // 4. Repaired CSV symlink updates BOTH mime and kind, enabling readsAsText.
        write(csvTarget, "a,b\n1,2\n");
        backend.describe(FolderModel::toMap(staleCsv));
        QTRY_COMPARE(backend.details().value("mime").toString(), QString("text/csv"));
        QCOMPARE(backend.details().value("kind").toString(), QString("spreadsheet"));
        QCOMPARE(backend.details().value("text").toString(), QString("a,b\n1,2\n"));

        // 5. Repaired PNG symlink updates mime, kind, and dimensions.
        QImage repairedImg(80, 50, QImage::Format_RGB32);
        repairedImg.fill(Qt::blue);
        QVERIFY(repairedImg.save(pngTarget, "PNG"));
        backend.describe(FolderModel::toMap(stalePng));
        QTRY_COMPARE(backend.details().value("mime").toString(), QString("image/png"));
        QCOMPARE(backend.details().value("kind").toString(), QString("image"));
        QCOMPARE(backend.details().value("width").toInt(), 80);
        QCOMPARE(backend.details().value("height").toInt(), 50);

        // 6. PreviewPane renders resolved glyph, sharp thumbnail, and dimensions for
        //    both extensionless PNG and repaired PNG symlink.
        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"));
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", ""}});
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", dir.path()}});
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QQmlComponent hostComp(&engine);
        hostComp.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 480; height: 680; visible: true
                property var currentItem: ({})
                QtObject {
                    id: mockPane
                    property var current: win.currentItem
                    property bool inTrash: false
                    property int currentIndex: 0
                    property var paneBackend: backend
                    property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [] }
                        function defaultAppName() { return "" }
                    }
                }
                Loader {
                    id: loader
                    objectName: "loader"
                    anchors.fill: parent
                    source: "qrc:/FolioUI/PreviewPane.qml"
                    onLoaded: item.folderPane = mockPane
                }
            }
        )", QUrl("file:///PreviewPaneSniffTest.qml"));
        QVERIFY2(hostComp.isReady(), qPrintable(hostComp.errorString()));
        std::unique_ptr<QObject> root(hostComp.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *loader = window->findChild<QQuickItem *>("loader");
        QVERIFY(loader);
        auto *pane = loader->property("item").value<QQuickItem *>();
        QVERIFY(pane);
        auto *heroGlyph = pane->findChild<QQuickItem *>("heroGlyph");
        QVERIFY(heroGlyph);

        const auto visibleSharpSource = [&] {
            for (QQuickItem *child : pane->findChildren<QQuickItem *>()) {
                if (child->inherits("QQuickImage") && child->isVisible()
                    && child->property("source").toUrl().toString().contains("/sharp/"))
                    return child->property("source").toUrl().toString();
            }
            return QString();
        };

        // Extensionless PNG in PreviewPane.
        const QFileInfo photoInfo(photo);
        root->setProperty("currentItem", QVariantMap{
            {"path", photo}, {"name", "photo"}, {"isDir", false}, {"kind", "other"},
            {"mime", unnamed}, {"size", photoInfo.size()}, {"modified", photoInfo.lastModified()}
        });
        QTRY_COMPARE(pane->property("kind").toString(), QString("image"));
        QCOMPARE(pane->property("type").toString(), QString("image/png"));
        QCOMPARE(heroGlyph->property("name").toString(), QString("pictures"));
        QTRY_VERIFY2(visibleSharpSource().contains("image%2Fpng"), qPrintable(visibleSharpSource()));

        // Extensionless plain text in PreviewPane switches to text preview.
        const QFileInfo notesInfo(notes);
        root->setProperty("currentItem", QVariantMap{
            {"path", notes}, {"name", "notes"}, {"isDir", false}, {"kind", "other"},
            {"mime", unnamed}, {"size", notesInfo.size()}, {"modified", notesInfo.lastModified()}
        });
        QTRY_COMPARE(pane->property("kind").toString(), QString("text"));
        QCOMPARE(pane->property("type").toString(), QString("text/plain"));
        QVERIFY(pane->property("listed").toBool());

        // Repaired PNG symlink (stale broken entry) in PreviewPane.
        root->setProperty("currentItem", FolderModel::toMap(stalePng));
        QTRY_COMPARE(pane->property("kind").toString(), QString("image"));
        QCOMPARE(pane->property("type").toString(), QString("image/png"));
        QVERIFY(!pane->property("invalidLink").toBool());
        QCOMPARE(heroGlyph->property("name").toString(), QString("pictures"));
        QTRY_VERIFY2(visibleSharpSource().contains("image%2Fpng"), qPrintable(visibleSharpSource()));
    }

    void previewerClassifiesEmptyExtensionCodeFilesConsistently()
    {
        QCOMPARE(Previewer::viewerFor("application/x-zerosize", false, "zig"), QString("text"));
        QCOMPARE(Previewer::viewerFor("application/x-zerosize", false, "conf"), QString("text"));
        QCOMPARE(Previewer::viewerFor("application/x-zerosize", false, "env"), QString("text"));
        QCOMPARE(Previewer::viewerFor("application/x-zerosize", false), QString("other"));

        QTemporaryDir dir;
        const QString emptyZig = dir.filePath("empty.zig");
        const QString emptyConf = dir.filePath("empty.conf");
        const QString emptyEnv = dir.filePath("app.env");
        write(emptyZig, "");
        write(emptyConf, "");
        write(emptyEnv, "");

        Previewer previewer;
        Backend backend(dir.path());
        for (const QString &path : {emptyZig, emptyConf, emptyEnv}) {
            previewer.start(path, false, "name");
            QTRY_VERIFY(!previewer.readingText());
            QCOMPARE(previewer.viewer(), QString("text"));
            const QString previewKind = previewer.item().value("kind").toString();
            QVERIFY2(previewKind == "code" || previewKind == "text", qPrintable(previewKind));

            const FolderModel::Entry entry = FolderModel::entryFor(QFileInfo(path), QMimeDatabase());
            backend.describe(FolderModel::toMap(entry));
            QTRY_VERIFY(!backend.describing());
            const QString descKind = backend.details().value("kind", entry.kind).toString();
            const QString descMime = backend.details().value("mime", entry.mime).toString();
            QVERIFY(Previewer::readsAsText(descKind, descMime));
        }
    }

    void archiveCacheHitPreservesListingAndInvalidatesOnChange()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("v1");
        write(dir.filePath("v1/alpha.txt"), "one");
        const QString archive = dir.filePath("bundle.tar");
        pack(archive, dir.filePath("v1"), {"alpha.txt"});
        QCOMPARE(::chmod(QFile::encodeName(archive).constData(), 0644), 0);

        const QString other = dir.filePath("other.txt");
        write(other, "hello");

        const auto makeArchiveItem = [&] {
            const QFileInfo info(archive);
            return QVariantMap{{"path", archive}, {"name", info.fileName()}, {"isDir", false},
                               {"kind", "archive"}, {"mime", "application/x-tar"},
                               {"size", info.size()}, {"modified", info.lastModified()}};
        };
        const QFileInfo otherInfo(other);
        const QVariantMap otherItem{{"path", other}, {"name", otherInfo.fileName()}, {"isDir", false},
                                    {"kind", "text"}, {"mime", "text/plain"},
                                    {"size", otherInfo.size()}, {"modified", otherInfo.lastModified()}};

        Backend backend(dir.path());
        const QVariantMap archiveV1 = makeArchiveItem();
        backend.describe(archiveV1);
        QTRY_COMPARE(backend.details().value("text").toString(), QString("alpha.txt"));
        QCOMPARE(backend.details().value("permissions").toString(), QString("rw-r--r--"));

        // Step away to another file.
        backend.describe(otherItem);
        QTRY_COMPARE(backend.details().value("text").toString(), QString("hello"));

        // Change permissions without altering mtime/size so the cache key still matches
        // and Worker 1's completion visibly updates permissions.
        QCOMPARE(::chmod(QFile::encodeName(archive).constData(), 0640), 0);

        QStringList observedTexts;
        auto conn = connect(&backend, &Backend::detailsChanged, &backend, [&] {
            observedTexts << backend.details().value("text").toString();
        });

        // Revisit archive: cached "text" appears synchronously and is never wiped
        // when Worker 1 finishes refreshing statx metadata.
        backend.describe(archiveV1);
        QCOMPARE(backend.details().value("text").toString(), QString("alpha.txt"));
        QTRY_COMPARE(backend.details().value("permissions").toString(), QString("rw-r-----"));
        QCOMPARE(backend.details().value("text").toString(), QString("alpha.txt"));
        disconnect(conn);
        QVERIFY(!observedTexts.isEmpty());
        for (const QString &t : observedTexts)
            QCOMPARE(t, QString("alpha.txt"));

        // Step away immediately and return: cache entry still retains "text".
        backend.describe(otherItem);
        QTRY_COMPARE(backend.details().value("text").toString(), QString("hello"));
        backend.describe(archiveV1);
        QCOMPARE(backend.details().value("text").toString(), QString("alpha.txt"));

        // Modify the archive on disk (new content, size, and mtime): cache misses
        // and bsdtar refreshes the listing.
        QDir(dir.path()).mkpath("v2");
        write(dir.filePath("v2/beta-longer-name.txt"), "two-updated-content");
        pack(archive, dir.filePath("v2"), {"beta-longer-name.txt"});
        QFile f(archive);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(archiveV1.value("modified").toDateTime().addSecs(5), QFileDevice::FileModificationTime));
        f.close();

        const QVariantMap archiveV2 = makeArchiveItem();
        QVERIFY(archiveV2.value("modified") != archiveV1.value("modified")
                || archiveV2.value("size") != archiveV1.value("size"));
        backend.describe(archiveV2);
        QTRY_COMPARE(backend.details().value("text").toString(), QString("beta-longer-name.txt"));

        // If an archive is cached with an empty listing (e.g. stepping away after
        // Worker 1 before bsdtar finishes), revisiting retries archiveNames().
        QDir(dir.path()).mkpath("v3");
        write(dir.filePath("v3/gamma.txt"), "three");
        const QString retryArchive = dir.filePath("retry.tar");
        pack(retryArchive, dir.filePath("v3"), {"gamma.txt"});
        QCOMPARE(::chmod(QFile::encodeName(retryArchive).constData(), 0644), 0);
        const QFileInfo retryInfo(retryArchive);
        const QVariantMap retryItem{{"path", retryArchive}, {"name", retryInfo.fileName()}, {"isDir", false},
                                    {"kind", "archive"}, {"mime", "application/x-tar"},
                                    {"size", retryInfo.size()}, {"modified", retryInfo.lastModified()}};
        bool steppedAway = false;
        QMetaObject::Connection abortBeforeListing;
        abortBeforeListing = connect(&backend, &Backend::detailsChanged, &backend, [&] {
            if (!steppedAway && backend.details().contains("permissions")
                && backend.details().value("text").toString().isEmpty()) {
                steppedAway = true;
                disconnect(abortBeforeListing);
                backend.describe(otherItem);
            }
        });
        backend.describe(retryItem);
        QTRY_VERIFY(steppedAway);
        QTRY_COMPARE(backend.details().value("text").toString(), QString("hello"));

        // Cache hit has permissions but empty text -> retries bsdtar and populates listing.
        backend.describe(retryItem);
        QCOMPARE(backend.details().value("permissions").toString(), QString("rw-r--r--"));
        QVERIFY(backend.details().value("text").toString().isEmpty());
        QTRY_COMPARE(backend.details().value("text").toString(), QString("gamma.txt"));

        // A failed archive listing (e.g. chmod 000 -> "Couldn't list this archive.")
        // is not marked as listed in cache, so restoring read permission (same mtime/size)
        // retries bsdtar and populates the real archive listing.
        if (::geteuid() != 0) {
            QDir(dir.path()).mkpath("v4");
            write(dir.filePath("v4/secret.txt"), "four");
            const QString lockedArchive = dir.filePath("locked.tar");
            pack(lockedArchive, dir.filePath("v4"), {"secret.txt"});
            QCOMPARE(::chmod(QFile::encodeName(lockedArchive).constData(), 0000), 0);
            const auto unlock = qScopeGuard([&] {
                ::chmod(QFile::encodeName(lockedArchive).constData(), 0644);
            });
            const QFileInfo lockedInfo(lockedArchive);
            const QVariantMap lockedItem{{"path", lockedArchive}, {"name", lockedInfo.fileName()}, {"isDir", false},
                                         {"kind", "archive"}, {"mime", "application/x-tar"},
                                         {"size", lockedInfo.size()}, {"modified", lockedInfo.lastModified()}};
            backend.describe(lockedItem);
            QTRY_COMPARE(backend.details().value("text").toString(), QString("Couldn't list this archive."));

            // Restore read permission without changing mtime/size, step away, and revisit.
            QCOMPARE(::chmod(QFile::encodeName(lockedArchive).constData(), 0644), 0);
            backend.describe(otherItem);
            QTRY_COMPARE(backend.details().value("text").toString(), QString("hello"));
            backend.describe(lockedItem);
            QTRY_COMPARE(backend.details().value("text").toString(), QString("secret.txt"));
        }
    }

    void canExtractAndCanBurnAvoidContentSniffing()
    {
        QTemporaryDir dir;
        FileOps ops;

        // Extensionless files whose magic headers content-sniff as archive or
        // burnable disk-image types must not be sniffed synchronously on the
        // UI thread by canExtract() or canBurn().
        const QMimeDatabase mimes;
        const QString hiddenZip = dir.filePath("hidden-zip");
        QByteArray zipHeader("PK\x03\x04", 4);
        zipHeader.append(QByteArray(64, '\0'));
        write(hiddenZip, zipHeader);
        QCOMPARE(mimes.mimeTypeForFile(hiddenZip, QMimeDatabase::MatchContent).name(), QString("application/zip"));
        QVERIFY(!ops.canExtract({hiddenZip}));

        const QString hiddenIso = dir.filePath("hidden-iso");
        QByteArray isoAppImageHeader(64, '\0');
        isoAppImageHeader.replace(0, 11, QByteArray("\x7f""ELF\x00\x00\x00\x00""AI\x01", 11));
        write(hiddenIso, isoAppImageHeader);
        QVERIFY(mimes.mimeTypeForFile(hiddenIso, QMimeDatabase::MatchContent).inherits("application/x-cd-image"));
        QVERIFY(!ops.canBurn(hiddenIso));

        const QString hiddenImg = dir.filePath("hidden-img");
        QByteArray squashfsHeader("hsqs", 4);
        squashfsHeader.append(QByteArray(64, '\0'));
        write(hiddenImg, squashfsHeader);
        QVERIFY(mimes.mimeTypeForFile(hiddenImg, QMimeDatabase::MatchContent).inherits("application/x-raw-disk-image"));
        QVERIFY(!ops.canBurn(hiddenImg));

        // Unreadable (chmod 000) regular files still evaluate by extension
        // without opening or reading file bytes.
        const QString lockedZip = dir.filePath("locked.zip");
        const QString lockedTarZst = dir.filePath("locked.tar.zst");
        const QString lockedTxtGz = dir.filePath("locked.txt.gz");
        const QString lockedIso = dir.filePath("locked.iso");
        const QString lockedImg = dir.filePath("locked.img");
        for (const QString &path : {lockedZip, lockedTarZst, lockedTxtGz, lockedIso, lockedImg})
            write(path, "x");
        if (::geteuid() != 0) {
            for (const QString &path : {lockedZip, lockedTarZst, lockedTxtGz, lockedIso, lockedImg})
                QCOMPARE(::chmod(QFile::encodeName(path).constData(), 0000), 0);
        }
        const auto restorePerms = qScopeGuard([&] {
            for (const QString &path : {lockedZip, lockedTarZst, lockedTxtGz, lockedIso, lockedImg})
                ::chmod(QFile::encodeName(path).constData(), 0600);
        });
        QVERIFY(ops.canExtract({lockedZip}));
        QVERIFY(ops.canExtract({lockedTarZst}));
        QVERIFY(ops.canExtract({lockedZip, lockedTarZst}));
        QVERIFY(!ops.canExtract({lockedTxtGz}));
        QVERIFY(!ops.canExtract({lockedIso}));
        QVERIFY(ops.canBurn(lockedIso));
        QVERIFY(ops.canBurn(lockedImg));

        // Non-regular files (directories, broken symlinks, FIFOs) never match,
        // even when named with archive or disc image extensions.
        const QString dirZip = dir.filePath("folder.zip");
        const QString dirIso = dir.filePath("folder.iso");
        QVERIFY(QDir().mkdir(dirZip));
        QVERIFY(QDir().mkdir(dirIso));
        QVERIFY(!ops.canExtract({dirZip}));
        QVERIFY(!ops.canBurn(dirIso));

        const QString brokenZip = dir.filePath("broken.zip");
        const QString brokenIso = dir.filePath("broken.iso");
        QVERIFY(QFile::link("/nonexistent/archive.zip", brokenZip));
        QVERIFY(QFile::link("/nonexistent/image.iso", brokenIso));
        QVERIFY(!ops.canExtract({brokenZip}));
        QVERIFY(!ops.canBurn(brokenIso));

        const QString fifoZip = dir.filePath("pipe.zip");
        const QString fifoIso = dir.filePath("pipe.iso");
        QCOMPARE(::mkfifo(QFile::encodeName(fifoZip).constData(), 0600), 0);
        QCOMPARE(::mkfifo(QFile::encodeName(fifoIso).constData(), 0600), 0);
        QVERIFY(!ops.canExtract({fifoZip}));
        QVERIFY(!ops.canBurn(fifoIso));
    }

    void previewWindowLiveRetranslatesFormatBindings()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("sub"));
        write(dir.filePath("notes.txt"), QByteArray(1500, 'a'));
        write(dir.filePath("sub/one.txt"), "1");
        write(dir.filePath("sub/two.txt"), "2");
        const QString dangling = dir.filePath("dangling");
        QCOMPARE(::symlink("/nonexistent/missing", QFile::encodeName(dangling).constData()), 0);

        write(dir.filePath("language"), "en\n");
        write(dir.filePath("en.json"),
              R"({"%1 KB": "%1 KB", "%1 · %2": "%1 · %2",
                  "%Ln items": {"one": "%Ln item", "other": "%Ln items"},
                  "Folder · %Ln items": {"one": "Folder · %Ln item", "other": "Folder · %Ln items"},
                  "Broken link": "Broken link"})");
        write(dir.filePath("fr.json"),
              R"({"%1 KB": "%1\u00a0Ko", "%1 · %2": "%1 ・ %2",
                  "%Ln items": {"one": "%Ln élément", "many": "%Ln éléments", "other": "%Ln éléments"},
                  "Folder · %Ln items": {"one": "Dossier · %Ln élément", "many": "Dossier · %Ln éléments", "other": "Dossier · %Ln éléments"},
                  "Broken link": "Lien cassé"})");

        const QLocale wasLocale;
        const Qt::LayoutDirection wasDirection = QGuiApplication::layoutDirection();
        Translator translator(dir.filePath("language"), dir.path());
        QCoreApplication::installTranslator(&translator);
        const auto restore = qScopeGuard([&] {
            QCoreApplication::removeTranslator(&translator);
            QLocale::setDefault(wasLocale);
            QGuiApplication::setLayoutDirection(wasDirection);
        });

        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        Previewer previewer;
        previewer.start(dir.filePath("notes.txt"), false, "name");

        QmlTestHost host(&thumbnails, false);
        QObject::connect(&translator, &Translator::changed, &host.engine, &QQmlEngine::retranslate);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("previewer", &previewer);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);

        const auto allTexts = [&] {
            QStringList result;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->isVisible() && item->property("text").isValid()) {
                    const QString t = item->property("text").toString();
                    if (!t.isEmpty())
                        result << t;
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(window->contentItem());
            return result;
        };
        const auto hasTextContaining = [&](const QString &needle) {
            for (const QString &t : allTexts())
                if (t.contains(needle))
                    return true;
            return false;
        };
        const auto switchLanguage = [&](const QByteArray &code) {
            const QString tmp = dir.filePath("language.tmp");
            write(tmp, code + "\n");
            QCOMPARE(::rename(QFile::encodeName(tmp).constData(),
                              QFile::encodeName(dir.filePath("language")).constData()), 0);
            QTRY_COMPARE_WITH_TIMEOUT(translator.language(), QString::fromLatin1(code), 2000);
        };

        // 1. File summary (Format.summary) retranslates live when language switches.
        QTRY_VERIFY(hasTextContaining("1.5 KB"));
        switchLanguage("fr");
        QTRY_VERIFY(hasTextContaining(QStringLiteral("・ 1,5\u00a0Ko")));

        // 2. Folder view count (Format.count) and header summary retranslate live.
        switchLanguage("en");
        previewer.show(dir.filePath("sub"));
        QTRY_VERIFY(hasTextContaining("Folder · 2 items"));
        QTRY_VERIFY(allTexts().contains("2 items"));
        switchLanguage("fr");
        QTRY_VERIFY(hasTextContaining(QStringLiteral("Dossier · 2 éléments")));
        QTRY_VERIFY(allTexts().contains(QStringLiteral("2 éléments")));

        // 3. Invalid link view (Format.summary in header and body) retranslates live.
        switchLanguage("en");
        previewer.show(dangling);
        QTRY_COMPARE(allTexts().count("Broken link"), 2);
        switchLanguage("fr");
        QTRY_COMPARE(allTexts().count(QStringLiteral("Lien cassé")), 2);

        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join('\n')));
    }

    void previewLocalizedIntegersRetranslateLive()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("files"));
        const QString notePath = dir.filePath("files/a.txt");
        write(notePath, "hello");
        const QString imgPath = dir.filePath("files/b.png");
        QImage img(320, 240, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(imgPath, "PNG"));

        write(dir.filePath("language"), "en\n");
        write(dir.filePath("en.json"), R"({"%1 of %2": "%1 of %2", "%1 × %2": "%1 × %2"})");
        write(dir.filePath("fa.json"), R"({"%1 of %2": "%1 از %2", "%1 × %2": "%1 × %2"})");

        Translator translator(dir.filePath("language"), dir.path());
        QCoreApplication::installTranslator(&translator);
        const auto restore = qScopeGuard([&] {
            QCoreApplication::removeTranslator(&translator);
        });

        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        Previewer previewer;
        previewer.start(notePath, false, "name");
        Backend backend(dir.filePath("files"));

        // Deliberately do not connect engine.retranslate() so this verifies
        // translator.language itself drives live digit reformatting.
        QmlTestHost previewHost(&thumbnails, false);
        previewHost.setContextProperty("translator", &translator);
        previewHost.setContextProperty("theme", &theme);
        previewHost.setContextProperty("previewer", &previewer);
        previewHost.setContextProperty("backend", &backend);
        previewHost.setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", dir.path()}});
        previewHost.setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QVERIFY2(previewHost.loadUrl(QUrl("qrc:/FolioUI/PreviewWindow.qml")), qPrintable(previewHost.lastError));
        QQuickWindow *previewWin = previewHost.window;
        QVERIFY(previewWin);

        QmlTestHost paneHost(&thumbnails, false);
        paneHost.setContextProperty("translator", &translator);
        paneHost.setContextProperty("theme", &theme);
        paneHost.setContextProperty("backend", &backend);
        paneHost.setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", dir.path()}});
        paneHost.setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QVERIFY2(paneHost.loadData(R"qml(
            import QtQuick
            Window {
                id: win
                width: 480; height: 640; visible: true
                property var currentItem: ({})
                QtObject {
                    id: mockPane
                    property var current: win.currentItem
                    property bool inTrash: false
                    property int currentIndex: 0
                    property var paneBackend: backend
                    property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [] }
                        function defaultAppName() { return "" }
                    }
                }
                PreviewPane {
                    anchors.fill: parent
                    folderPane: mockPane
                }
            }
        )qml", QUrl("qrc:/FolioUI/PreviewPaneLocalizedIntTest.qml")), qPrintable(paneHost.lastError));
        QQuickWindow *paneWin = paneHost.window;
        QVERIFY(paneWin);

        const QFileInfo fi(imgPath);
        paneHost.root->setProperty("currentItem", QVariantMap{
            {"path", imgPath}, {"name", fi.fileName()}, {"isDir", false},
            {"kind", "image"}, {"mime", "image/png"}, {"size", fi.size()}, {"modified", fi.lastModified()}
        });

        const auto allTexts = [](QQuickWindow *w) {
            QStringList result;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->isVisible() && item->property("text").isValid()) {
                    const QString t = item->property("text").toString();
                    if (!t.isEmpty())
                        result << t;
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(w->contentItem());
            return result;
        };
        const auto switchLanguage = [&](const QByteArray &code) {
            const QString tmp = dir.filePath("language.tmp");
            write(tmp, code + "\n");
            QCOMPARE(::rename(QFile::encodeName(tmp).constData(),
                              QFile::encodeName(dir.filePath("language")).constData()), 0);
            QTRY_COMPARE_WITH_TIMEOUT(translator.language(), QString::fromLatin1(code), 2000);
        };

        QTRY_VERIFY(allTexts(previewWin).contains("1 of 2"));
        QTRY_VERIFY(allTexts(paneWin).contains(QStringLiteral("320 × 240")));

        switchLanguage("fa");
        const QLocale faLocale;
        const QString faOne = faLocale.toString(1), faTwo = faLocale.toString(2);
        const QString faW = faLocale.toString(320), faH = faLocale.toString(240);
        QVERIFY2(faW != QStringLiteral("320"), qPrintable(faW));
        QTRY_VERIFY(allTexts(previewWin).contains(QStringLiteral("%1 از %2").arg(faOne, faTwo)));
        QTRY_VERIFY(allTexts(paneWin).contains(QStringLiteral("%1 × %2").arg(faW, faH)));

        switchLanguage("en");
        QTRY_VERIFY(allTexts(previewWin).contains("1 of 2"));
        QTRY_VERIFY(allTexts(paneWin).contains(QStringLiteral("320 × 240")));

        QVERIFY2(previewHost.warnings.isEmpty(), qPrintable(previewHost.warnings.join('\n')));
        QVERIFY2(paneHost.warnings.isEmpty(), qPrintable(paneHost.warnings.join('\n')));
    }

    void deduplicatedReadsAsTextAndLinkKindHelpers()
    {
        // Backend::readsAsText delegates to Previewer::readsAsText consistently.
        struct TextCase { QString kind, mime; bool expected; };
        const QList<TextCase> textCases{
            {"text", "text/plain", true},
            {"code", "text/x-python", true},
            {"spreadsheet", "text/csv", true},
            {"spreadsheet", "text/tab-separated-values", true},
            {"spreadsheet", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", false},
            {"archive", "application/zip", false},
            {"other", "application/octet-stream", false},
        };
        for (const auto &c : textCases) {
            QCOMPARE(Previewer::readsAsText(c.kind, c.mime), c.expected);
            QCOMPARE(Backend::readsAsText(c.kind, c.mime), c.expected);
        }

        // Canonical symlink errno mapping and invalid-link kind predicate.
        QCOMPARE(FolderModel::linkKindForError(ELOOP), QStringLiteral("loop"));
        QCOMPARE(FolderModel::linkKindForError(EACCES), QStringLiteral("unreadable"));
        QCOMPARE(FolderModel::linkKindForError(EPERM), QStringLiteral("unreadable"));
        QCOMPARE(FolderModel::linkKindForError(ENOENT), QStringLiteral("broken"));
        QCOMPARE(FolderModel::linkKindForError(ENOTDIR), QStringLiteral("broken"));

        QVERIFY(FolderModel::isInvalidLinkKind(QStringLiteral("broken")));
        QVERIFY(FolderModel::isInvalidLinkKind(QStringLiteral("loop")));
        QVERIFY(FolderModel::isInvalidLinkKind(QStringLiteral("unreadable")));
        QVERIFY(!FolderModel::isInvalidLinkKind(QStringLiteral("folder")));
        QVERIFY(!FolderModel::isInvalidLinkKind(QStringLiteral("text")));
        QVERIFY(!FolderModel::isInvalidLinkKind(QString()));
    }

    // M8: PreviewPane primary button says "Extract" for archives (matching Backend::open),
    //     not "Open with <app>", while non-archives and trashed archives still name their app.
    void previewPaneArchiveButtonMatchesExtractAction()
    {
        if (QStandardPaths::findExecutable("bsdtar").isEmpty())
            QSKIP("bsdtar not installed");

        QTemporaryDir dir;
        const auto dataHome = dataHomeAt(dir.filePath("data"));
        const QString srcDir = dir.filePath("src");
        QVERIFY(QDir().mkdir(srcDir));
        write(srcDir + "/inside.txt", "extracted payload");
        const QString archivePath = dir.filePath("bundle.zip");
        pack(archivePath, srcDir, {"inside.txt"});
        const QString notePath = dir.filePath("readme.txt");
        write(notePath, "plain text");

        FileOps fileOps;
        Backend backend(dir.path());
        backend.setFileOps(&fileOps);
        Theme theme(dir.filePath("theme"));
        Translator translator(dir.filePath("language"), dir.path());

        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", dir.path()}});
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("realFileOps", &fileOps);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Item {
                id: host
                width: 360; height: 640
                property bool paneInTrash: false
                property int canExtractCalls: 0
                property int inTrashCalls: 0
                property var currentItem: ({})
                property QtObject fakePane: QtObject {
                    property var current: host.currentItem
                    property bool inTrash: host.paneInTrash
                    property var paneBackend: backend
                    property QtObject paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor(path, mime) { return [] }
                        function canExtract(paths) { host.canExtractCalls++; return realFileOps.canExtract(paths) }
                        function inTrash(path) { host.inTrashCalls++; return realFileOps.inTrash(path) }
                        function defaultAppName(mime) {
                            if (mime === "application/zip" || mime === "application/x-compressed-tar") return "Archive Manager"
                            if (mime === "application/gzip") return "Gzip Viewer"
                            if (mime === "application/vnd.efi.iso" || mime === "application/x-cd-image") return "Disk Image Mounter"
                            if (mime === "text/plain") return "Plain"
                            return ""
                        }
                    }
                }
                PreviewPane {
                    id: preview
                    objectName: "previewPane"
                    anchors.fill: parent
                    folderPane: host.fakePane
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/PreviewPaneArchiveButtonTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> host(component.create());
        QVERIFY(host);

        QObject *openButton = host->findChild<QObject *>("openButton");
        QVERIFY(openButton);

        const auto select = [&](const QString &path, const QString &kind, const QString &mime, bool isDir = false) {
            const QFileInfo fi(path);
            host->setProperty("currentItem", QVariantMap{
                {"path", path}, {"name", fi.fileName()}, {"isDir", isDir},
                {"kind", kind}, {"mime", mime}, {"size", fi.size()}, {"modified", fi.lastModified()}
            });
        };

        // 1. Non-archive shows "Open with Plain".
        select(notePath, "text", "text/plain");
        QTRY_COMPARE(backend.details().value("path").toString(), notePath);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open with Plain"));

        // 2. Regular archive never advertises "Open with Archive Manager" while pending
        //    (shows neutral "Open"), then settles on "Extract" once Backend::describe() finishes
        //    with zero UI-thread canExtract()/inTrash() calls, and clicking extracts it.
        select(archivePath, "archive", "application/zip");
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open"));
        QTRY_COMPARE(backend.details().value("path").toString(), archivePath);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Extract"));
        QCOMPARE(host->property("canExtractCalls").toInt(), 0);
        QCOMPARE(host->property("inTrashCalls").toInt(), 0);
        QVERIFY(QMetaObject::invokeMethod(openButton, "clicked"));
        QTRY_VERIFY(QFileInfo::exists(dir.filePath("inside.txt")));
        QCOMPARE(contents(dir.filePath("inside.txt")), QByteArray("extracted payload"));

        // 3. Exact parity with Backend::open() / FileOps::canExtract():
        //    - A FIFO named "fake.zip" is NOT a regular file -> keeps "Open with Archive Manager".
        //    - ISO and lone .txt.gz streams are NOT extractable -> keep "Open with <app>".
        //    - A directory named "*.zip" keeps "Open folder".
        const QString fifoPath = dir.filePath("fake.zip");
        QCOMPARE(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600), 0);
        QVERIFY(!fileOps.canExtract({fifoPath}));
        select(fifoPath, "archive", "application/zip");
        QTRY_COMPARE(backend.details().value("path").toString(), fifoPath);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open with Archive Manager"));

        const QString isoPath = dir.filePath("disc.iso");
        write(isoPath, "iso");
        QVERIFY(!fileOps.canExtract({isoPath}));
        select(isoPath, "disk", "application/x-cd-image");
        QTRY_COMPARE(backend.details().value("path").toString(), isoPath);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open with Disk Image Mounter"));

        const QString gzPath = dir.filePath("notes.txt.gz");
        write(gzPath, "gz");
        QVERIFY(!fileOps.canExtract({gzPath}));
        select(gzPath, "archive", "application/gzip");
        QTRY_COMPARE(backend.details().value("path").toString(), gzPath);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open with Gzip Viewer"));

        select(dir.filePath("folder.zip"), "folder", "inode/directory", true);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open folder"));

        // 4. Archive inside a trash folder reached outside the trash pane (e.g. hidden-file search)
        //    is rejected off-thread by Backend::describe() without calling paneFileOps.inTrash() on UI thread.
        const QString trashSub = FileOps::homeTrash() + "/files/sub";
        QVERIFY(QDir().mkpath(trashSub));
        const QString trashedZip = trashSub + "/trashed.zip";
        QVERIFY(QFile::copy(archivePath, trashedZip));
        QVERIFY(FileOps::inTrash(trashedZip));
        select(trashedZip, "archive", "application/zip");
        QTRY_COMPARE(backend.details().value("path").toString(), trashedZip);
        QCOMPARE(openButton->property("text").toString(), QStringLiteral("Open with Archive Manager"));

        // 5. Archive in a trashed pane also settles on "Open with Archive Manager" (not "Extract").
        host->setProperty("paneInTrash", true);
        select(archivePath, "archive", "application/zip");
        QTRY_COMPARE(backend.details().value("path").toString(), archivePath);
        QTRY_COMPARE(openButton->property("text").toString(), QStringLiteral("Open with Archive Manager"));
        QCOMPARE(host->property("canExtractCalls").toInt(), 0);
        QCOMPARE(host->property("inTrashCalls").toInt(), 0);
    }
};

QTEST_MAIN(MediaTests)
#include "test_media.moc"
