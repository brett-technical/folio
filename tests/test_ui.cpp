#include "test_helpers.h"

#include <QClipboard>
#include <QImage>
#include <QMimeData>
#include <QPainter>
#include <QQmlPropertyMap>
#include <QSignalSpy>

#include <algorithm>
#include <cmath>
#include <sys/stat.h>

class UiTests : public FolioTestBase {
    Q_OBJECT

private slots:
    void dragPicturesKeepTheLatestImage()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                width: 160; height: 64; visible: true
                DragPicture { id: picture; objectName: "picture" }
                Rectangle { objectName: "red"; width: 24; height: 24; color: "red" }
                Rectangle { objectName: "green"; x: 32; width: 24; height: 24; color: "lime" }
                Image { objectName: "preview"; x: 96; width: 24; height: 24; source: picture.url }
                Image { objectName: "later"; x: 128; width: 24; height: 24 }
            }
        )", QUrl("file:///DragPictureTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *picture = root->findChild<DragPicture *>("picture");
        auto *red = root->findChild<QQuickItem *>("red");
        auto *green = root->findChild<QQuickItem *>("green");
        auto *preview = root->findChild<QQuickItem *>("preview");
        auto *later = root->findChild<QQuickItem *>("later");
        QVERIFY(picture && red && green && preview && later);
        QSignalSpy ready(picture, &DragPicture::ready);
        const auto shown = [&](QQuickItem *image) {
            // grabWindow returns physical pixels, including at high DPI.
            const auto frame = window->grabWindow();
            const QPointF at = image->mapToScene(QPointF(12, 12)) * window->devicePixelRatio();
            return frame.isNull() ? QColor() : frame.pixelColor(at.toPoint());
        };
        QVERIFY(picture->capture(red));
        QTRY_COMPARE(ready.count(), 1);
        const QUrl first = picture->url();
        QVERIFY(!first.isEmpty());
        QTRY_COMPARE(shown(preview), QColor(Qt::red));
        // The URL must stay usable after QML's garbage collection, until
        // another capture replaces it, rather than referring to freed data.
        // Release the first consumer's pixels before collecting, then load
        // the saved URL in an initially empty Image.
        QVERIFY(preview->setProperty("source", QUrl()));
        engine.collectGarbage();
        QVERIFY(later->setProperty("source", first));
        QTRY_COMPARE(shown(later), QColor(Qt::red));
        QVERIFY(later->setProperty("source", QUrl()));
        ready.clear();
        QVERIFY(picture->capture(red));
        QVERIFY(picture->capture(green));
        QTRY_COMPARE(ready.count(), 1);
        QVERIFY(picture->url() != first);
        QTRY_COMPARE(shown(preview), QColor(Qt::green));
        QVERIFY(!picture->capture(nullptr));
        QCOMPARE(ready.count(), 1);
        QTRY_COMPARE(shown(preview), QColor(Qt::green));
    }

    void dragPicturesAllowPendingItemsAndWindowsToDisappear()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                width: 64; height: 64; visible: true
                Item {
                    objectName: "delegate"; anchors.fill: parent
                    DragPicture { objectName: "picture" }
                    Rectangle { objectName: "source"; width: 24; height: 24; color: "red" }
                }
            }
        )", QUrl("file:///PendingDragPictureTest.qml"));
        // Remove just the source, the delegate and its helper while the
        // window keeps rendering, or the whole window, with a grab queued.
        for (int i = 0; i < 18; ++i) {
            std::unique_ptr<QObject> root(component.create());
            QVERIFY2(root, qPrintable(component.errorString()));
            auto *window = qobject_cast<QQuickWindow *>(root.get());
            QVERIFY(QTest::qWaitForWindowExposed(window));
            auto *picture = root->findChild<DragPicture *>("picture");
            auto *source = root->findChild<QQuickItem *>("source");
            QVERIFY(picture && source);
            QSignalSpy ready(picture, &DragPicture::ready);
            QVERIFY(picture->capture(source));
            if (i % 3 == 2) {
                QPointer<DragPicture> closing(picture);
                root.reset();
                QVERIFY(closing.isNull());
                QCoreApplication::processEvents();
            } else {
                if (i % 3 == 0) {
                    delete source;
                } else {
                    // Scrolling away removes the source and helper while
                    // their window stays open to finish the pending capture.
                    QPointer<DragPicture> removedPicture(picture);
                    QPointer<QQuickItem> removedSource(source);
                    auto *delegate = root->findChild<QQuickItem *>("delegate");
                    QVERIFY(delegate);
                    delete delegate;
                    QVERIFY(removedPicture.isNull());
                    QVERIFY(removedSource.isNull());
                }
                // A rendered frame is the boundary for the pending grab.
                QSignalSpy frame(window, &QQuickWindow::frameSwapped);
                window->update();
                QTRY_VERIFY(!frame.isEmpty());
                QCOMPARE(ready.count(), 0);
            }
        }
    }

    void fileDelegatesPrepareDragPictures_data()
    {
        QTest::addColumn<QString>("delegate");
        QTest::newRow("list-and-columns") << QString("FileRow");
        QTest::newRow("grid") << QString("FileTile");
    }

    void fileDelegatesPrepareDragPictures()
    {
        QFETCH(QString, delegate);
        QTemporaryDir home;
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 640; height: 240; visible: true
                %1 {
                    id: entry; objectName: "entry"; width: 300; y: 20; height: %3
                    index: 0; name: "notes.txt"; path: "/notes.txt"; isDir: false
                    kind: "text"; mime: "text/plain"; extension: "TXT"
                    size: 1; modified: new Date(0); itemCount: -1; icon: ""; selected: false
                    %2
                }
                function pictureUrl() { return String(entry.dragImage) }
            }
        )").arg(delegate, delegate == "FileRow" ? "depth: 0; expanded: false" : "",
               delegate == "FileRow" ? "32" : "160").toUtf8(),
                          QUrl::fromLocalFile(sourceFolder() + "/DelegateDragPictureTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *entry = root->findChild<QQuickItem *>("entry");
        QVERIFY(entry);
        // Move out and back in: the real hover handler must precompute the
        // picture and keep its still-live URL for the drag.
        QTest::mouseMove(window, QPoint(600, 220));
        QTest::mouseMove(window, entry->mapToScene(QPointF(100, 16)).toPoint());
        QVariant url;
        QTRY_VERIFY((QMetaObject::invokeMethod(root.get(), "pictureUrl", Q_RETURN_ARG(QVariant, url)),
                     !url.toString().isEmpty()));
        auto *picture = entry->findChild<DragPicture *>();
        QVERIFY(picture);
        QCOMPARE(QUrl(url.toString()), picture->url());
    }

    void foldersSpringOpenUnderHeldFiles_data()
    {
        QTest::addColumn<QString>("delegate");
        QTest::newRow("list-and-columns") << QString("FileRow");
        QTest::newRow("grid") << QString("FileTile");
    }

    // Files held over a folder for a second open it, so they can be
    // dropped somewhere inside. Carried off sooner, it stays shut.
    void foldersSpringOpenUnderHeldFiles()
    {
        QFETCH(QString, delegate);
        QTemporaryDir home;
        QDir(home.path()).mkpath("folder");
        write(home.filePath("notes.txt"), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("folder", home.filePath("folder"));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 640; height: 240; visible: true
                property int opened: 0
                %1 {
                    width: 300; y: 20; height: %3
                    index: 0; name: "folder"; path: folder; isDir: true
                    kind: "folder"; mime: "inode/directory"; extension: ""
                    size: 0; modified: new Date(0); itemCount: 0; icon: ""; selected: false
                    %2
                    onActivated: opened += 1
                }
            }
        )").arg(delegate, delegate == "FileRow" ? "depth: 0; expanded: false" : "",
               delegate == "FileRow" ? "32" : "160").toUtf8(),
                          QUrl::fromLocalFile(sourceFolder() + "/SpringOpenTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(home.filePath("notes.txt"))});
        const auto hold = [&] {
            QDragEnterEvent enter(QPointF(100, 36), Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
            QGuiApplication::sendEvent(window, &enter);
            QVERIFY(enter.isAccepted());
        };
        hold();
        // Timing test: leave before SpringOpen's 1000 ms animation completes,
        // then wait past the full duration to confirm leaving cancelled it.
        QTest::qWait(300);
        QDragLeaveEvent leave;
        QGuiApplication::sendEvent(window, &leave);
        QTest::qWait(1200);
        QCOMPARE(root->property("opened").toInt(), 0);

        hold();
        // Negative invariant: must not open before SpringOpen's 700 ms pause + blinks elapse.
        QTest::qWait(600);
        QCOMPARE(root->property("opened").toInt(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(root->property("opened").toInt(), 1, 1500);
    }

    // The folders up the path take dropped files, lighting up under them:
    // the way out of a folder for something in it. They don't spring open,
    // and the folder shown isn't one of them.
    void pathBarFoldersTakeDrops()
    {
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("one/two"));
        write(home.filePath("one/two/notes.txt"), "x");
        write(home.filePath("one/two/more.txt"), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("one/two"));
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 700; height: 200; visible: true
                PathBar { width: 700 }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/PathBarDropTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        // Found through the items on screen: a Repeater's aren't its
        // QObject children.
        const std::function<QQuickItem *(QQuickItem *, const QString &)> find = [&](QQuickItem *in, const QString &folder) {
            if (in->objectName() == "crumbDrop" && in->property("folder").toString() == folder)
                return in;
            for (QQuickItem *child : in->childItems())
                if (QQuickItem *found = find(child, folder))
                    return found;
            return static_cast<QQuickItem *>(nullptr);
        };
        const auto crumbAt = [&](const QString &folder) {
            QQuickItem *item = find(window->contentItem(), folder);
            return item ? item->mapToScene(QPointF(item->width() / 2, item->height() / 2)) : QPointF(-1, -1);
        };
        // The folder shown takes nothing: its crumb has no folder to drop into,
        // and dragging over its coordinates is refused.
        QCOMPARE(crumbAt(home.filePath("one/two")), QPointF(-1, -1));
        QQuickItem *lastCrumb = find(window->contentItem(), QString());
        QVERIFY(lastCrumb);
        QCOMPARE(lastCrumb->parentItem()->property("text").toString(), QStringLiteral("two"));
        const QPointF two = lastCrumb->mapToScene(QPointF(lastCrumb->width() / 2, lastCrumb->height() / 2));
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(home.filePath("one/two/notes.txt"))});
        QDragEnterEvent enterLast(two, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterLast);
        QVERIFY(!enterLast.isAccepted());
        QVERIFY(!lastCrumb->property("lit").toBool());
        QVERIFY(fileOps.dropHint().isEmpty());

        const QPointF one = crumbAt(home.filePath("one"));
        QVERIFY(one.x() >= 0);

        // Dropped on a folder up the path, a file lands in it (and shows the drop hint while held).
        QDragEnterEvent enter(one, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enter);
        QVERIFY(enter.isAccepted());
        QCOMPARE(fileOps.dropHint(), QStringLiteral("Move to one"));
        QDropEvent drop(one, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &drop);
        QVERIFY(fileOps.dropHint().isEmpty());
        QTRY_VERIFY(QFile::exists(home.filePath("one/notes.txt")));
        QVERIFY(!QFile::exists(home.filePath("one/two/notes.txt")));
        QTRY_VERIFY(fileOps.busy().isEmpty());

        // Held over it, the folder lights up, and stays shut: past the
        // second a folder in the view springs open after, it's still the
        // folder below that's shown.
        QQuickItem *crumb = find(window->contentItem(), home.filePath("one"));
        QVERIFY(crumb);
        QVERIFY(!crumb->property("lit").toBool());
        QMimeData more;
        more.setUrls({QUrl::fromLocalFile(home.filePath("one/two/more.txt"))});
        QDragEnterEvent hold(one, Qt::CopyAction | Qt::LinkAction, &more, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &hold);
        QVERIFY(hold.isAccepted());
        QVERIFY(crumb->property("lit").toBool());
        QCOMPARE(fileOps.dropHint(), QStringLiteral("Move to one"));
        // Never asked to open, and never blinking on the way to it, for
        // the whole of the second and more a folder in the view takes.
        QSignalSpy opened(crumb, SIGNAL(opened()));
        QSignalSpy blinked(crumb, SIGNAL(litChanged()));
        QVERIFY(opened.isValid() && blinked.isValid());
        QTest::qWait(1300);
        QCOMPARE(opened.count(), 0);
        QCOMPARE(blinked.count(), 0);
        QCOMPARE(backend.path(), home.filePath("one/two"));
        QVERIFY(crumb->property("lit").toBool());
        QDragLeaveEvent leave;
        QGuiApplication::sendEvent(window, &leave);
        QVERIFY(!crumb->property("lit").toBool());
        QVERIFY(fileOps.dropHint().isEmpty());

        // The first crumb (~) also takes drops without its highlight clipping
        // at the Flickable's edge, while keeping the text at its resting x.
        QQuickItem *firstCrumb = find(window->contentItem(), home.path());
        QVERIFY(firstCrumb);
        QQuickItem *flick = findVisibleItem(window->contentItem(), [](QQuickItem *it) {
            return it->inherits("QQuickFlickable");
        });
        QVERIFY(flick);
        QVERIFY(firstCrumb->mapToItem(flick, QPointF(0, 0)).x() >= 0.0);
        QCOMPARE(firstCrumb->parentItem()->mapToScene(QPointF(0, 0)).x(), 26.0);
        const QPointF first = crumbAt(home.path());
        QVERIFY(first.x() >= 0);
        QDragEnterEvent enterFirst(first, Qt::CopyAction | Qt::LinkAction, &more, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterFirst);
        QVERIFY(enterFirst.isAccepted());
        QVERIFY(firstCrumb->property("lit").toBool());
        QDropEvent dropFirst(first, Qt::CopyAction | Qt::LinkAction, &more, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &dropFirst);
        QTRY_VERIFY(QFile::exists(home.filePath("more.txt")));
        QVERIFY(!QFile::exists(home.filePath("one/two/more.txt")));
        QTRY_VERIFY(fileOps.busy().isEmpty());
    }

    void filesDropIntoAFolderSprungOpen_data()
    {
        QTest::addColumn<QString>("viewType");
        QTest::addColumn<QString>("contents");
        for (const QString &view : {QString("FolderGrid"), QString("FolderList"), QString("FolderColumns")}) {
            const QString tag = view == "FolderGrid" ? "grid" : view == "FolderList" ? "list" : "columns";
            QTest::newRow(qPrintable(tag + "-empty")) << view << QString("empty");
            QTest::newRow(qPrintable(tag + "-same-count")) << view << QString("same-count");
            QTest::newRow(qPrintable(tag + "-subfolder")) << view << QString("subfolder");
        }
    }

    // Files held over a folder until it springs open, then let go of
    // without moving on, land in it (or in a subfolder that appears under
    // the pointer): the view that took the folder's place hears of the drag
    // it never saw arrive, including when the item count does not change.
    void filesDropIntoAFolderSprungOpen()
    {
        QFETCH(QString, viewType);
        QFETCH(QString, contents);
        QTemporaryDir home;
        // Start two levels deep so column view scrolls the sprung-open column
        // into the pointer's spot (with multiple ancestor ColumnDrops sharing
        // the window's single HeldDrag event filter).
        QDir(home.path()).mkpath("a/b/folder");
        const QString startPath = home.filePath("a/b");
        const QString folderPath = home.filePath("a/b/folder");
        const QString notesPath = home.filePath("a/b/notes.txt");
        write(notesPath, "x");
        if (contents == "same-count") {
            write(folderPath + "/a.txt", "a");
            write(folderPath + "/b.txt", "b");
        } else if (contents == "subfolder") {
            QDir(folderPath).mkpath("aaa");
            write(folderPath + "/zzz.txt", "z");
        }
        Backend backend(home.path());
        backend.navigate(startPath);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        // The grid and the list lie over the pane's drop area for empty
        // space, as in FolderPane; the columns have one of their own each.
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 640; height: 480; visible: true
                %1 { id: folderView; anchors.fill: parent }
                %2
            }
        )").arg(viewType, viewType == "FolderColumns" ? ""
                : "FolderDrop { anchors.fill: parent; z: -1; folder: backend.path; items: folderView }").toUtf8(),
                          QUrl::fromLocalFile(sourceFolder() + "/SpringDropTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        // Over the folder's tile or row, wherever the view puts it.
        const std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *in) {
            if (in->isVisible() && in->property("isDir").toBool() && in->property("path").toString() == folderPath)
                return in;
            for (QQuickItem *child : in->childItems())
                if (QQuickItem *found = find(child))
                    return found;
            return static_cast<QQuickItem *>(nullptr);
        };
        const std::function<QQuickItem *(QQuickItem *, const QString &, bool)> findDrop =
            [&](QQuickItem *in, const QString &path, bool backdrop) {
                if (in->isVisible() && in->isEnabled()
                    && in->property("folder").toString() == path
                    && in->property("containsDrag").isValid()
                    && in->property("items").isValid() == backdrop)
                    return in;
                for (QQuickItem *child : in->childItems())
                    if (QQuickItem *found = findDrop(child, path, backdrop))
                        return found;
                return static_cast<QQuickItem *>(nullptr);
            };
        QQuickItem *item = nullptr;
        QTRY_VERIFY((item = find(window->contentItem())) != nullptr);
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(notesPath)});
        QDragEnterEvent enter(at, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enter);
        QVERIFY(enter.isAccepted());
        QTRY_COMPARE_WITH_TIMEOUT(backend.path(), folderPath, 3000);
        QTRY_VERIFY(!backend.folder()->loading());

        QQuickItem *folderDrop = nullptr;
        QTRY_VERIFY((folderDrop = findDrop(window->contentItem(), folderPath, true)) != nullptr);
        if (contents == "subfolder") {
            const QString subPath = folderPath + "/aaa";
            QQuickItem *subDrop = nullptr;
            QTRY_VERIFY((subDrop = findDrop(window->contentItem(), subPath, false)) != nullptr);
            QTRY_VERIFY(subDrop->property("containsDrag").toBool());
            QVERIFY(!folderDrop->property("containsDrag").toBool());

            QDropEvent drop(at, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
            QGuiApplication::sendEvent(window, &drop);
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(subPath + "/notes.txt"), 3000);
            QVERIFY(!QFile::exists(folderPath + "/notes.txt"));
            QVERIFY(!QFile::exists(notesPath));
        } else {
            QTRY_VERIFY(folderDrop->property("containsDrag").toBool());

            QDropEvent drop(at, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
            QGuiApplication::sendEvent(window, &drop);
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(folderPath + "/notes.txt"), 3000);
            QVERIFY(!QFile::exists(notesPath));
        }
    }

    // When column navigation shifts the active column left out from under a
    // stationary pointer, leaving blank space to its right, the replayed drag
    // move clears its stale grab instead of dropping into it from blank space.
    void columnsNavigationClearsStaleDropTargetOverBlankSpace()
    {
        QTemporaryDir home;
        QDir(home.path()).mkpath("a/b/c");
        QDir(home.path()).mkpath("empty");
        const QString deepPath = home.filePath("a/b/c");
        const QString emptyPath = home.filePath("empty");
        const QString notesPath = home.filePath("notes.txt");
        write(notesPath, "x");
        Backend backend(home.path());
        backend.navigate(deepPath);
        QTRY_VERIFY(!backend.folder()->loading());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 640; height: 480; visible: true
                FolderColumns { anchors.fill: parent }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/SpringShiftTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        const std::function<QQuickItem *(QQuickItem *, const QString &)> findBackdrop =
            [&](QQuickItem *in, const QString &path) {
                if (in->isVisible() && in->isEnabled()
                    && in->property("folder").toString() == path
                    && in->property("containsDrag").isValid()
                    && in->property("items").isValid())
                    return in;
                for (QQuickItem *child : in->childItems())
                    if (QQuickItem *found = findBackdrop(child, path))
                        return found;
                return static_cast<QQuickItem *>(nullptr);
            };
        QQuickItem *hereDrop = nullptr;
        QTRY_VERIFY((hereDrop = findBackdrop(window->contentItem(), deepPath)) != nullptr);

        // Hold near the right edge of `here` (`a/b/c`, at x in [379, 639]).
        // Navigating to `empty` puts `home` at [0, 260] and `here` (`empty`)
        // at [261, 521], leaving blank space at x in [522, 640] under `at`.
        const QPointF at = hereDrop->mapToScene(QPointF(hereDrop->width() - 20, 100));
        QVERIFY(at.x() > 540);
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(notesPath)});
        QDragEnterEvent enter(at, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enter);
        QVERIFY(enter.isAccepted());
        QVERIFY(hereDrop->property("containsDrag").toBool());

        backend.navigate(emptyPath);
        QTRY_COMPARE_WITH_TIMEOUT(backend.path(), emptyPath, 3000);
        QTRY_VERIFY(!backend.folder()->loading());
        QTRY_VERIFY(!hereDrop->property("containsDrag").toBool());

        QDropEvent drop(at, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &drop);
        QVERIFY(!drop.isAccepted());
        QVERIFY(QFile::exists(notesPath));
        QVERIFY(!QFile::exists(emptyPath + "/notes.txt"));
    }

    // The list gives the rows it scrolls out to the files it scrolls in.
    // One that lands under a still pointer is still hovered, so it takes a
    // new picture for dragging there rather than keep its last file's.
    void listRowsReusedUnderThePointerRetakeTheirDragPicture()
    {
        QTemporaryDir home;
        for (int i = 0; i < 100; ++i)
            write(home.filePath(QString("file%1.txt").arg(i, 3, 10, QChar('0'))), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        std::unique_ptr<QQmlPropertyMap> plugins(QQmlPropertyMap::create());
        plugins->insert("views", QVariantMap{});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", plugins.get());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->count(), 100);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 640; height: 320; visible: true
                FolderList { id: list; objectName: "list"; anchors.fill: parent }
                function pictureUrl(index) { return String(list.itemAtIndex(index).dragImage) }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ReusedRowTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *list = root->findChild<QQuickItem *>("list");
        QVERIFY(list);
        const auto row = [&](int index) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, index));
            return item;
        };
        const auto picture = [&](int index) {
            QVariant url;
            QMetaObject::invokeMethod(root.get(), "pictureUrl", Q_RETURN_ARG(QVariant, url), Q_ARG(QVariant, index));
            return url.toString();
        };
        QTRY_VERIFY(row(2));
        QTest::mouseMove(window, QPoint(600, 300));
        QTest::mouseMove(window, row(2)->mapToScene(QPointF(100, 16)).toPoint());
        QTRY_VERIFY(!picture(2).isEmpty());
        const QString before = picture(2);

        // Pages on, between two frames, another file is where file 2 was,
        // in the row file 2 had.
        QPointer<QQuickItem> reused = row(2);
        QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, 50), Q_ARG(int, 1));
        QMetaObject::invokeMethod(list, "forceLayout");
        QVERIFY(reused && reused->isVisible());
        const int index = reused->property("index").toInt();
        QVERIFY(index > 2);
        QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, index - 2), Q_ARG(int, 1));
        QMetaObject::invokeMethod(list, "forceLayout");
        QCOMPARE(row(index), reused.data());
        QTRY_VERIFY(!picture(index).isEmpty() && picture(index) != before);
    }

    void columnsShowEachFolderInItsOwnOrder()
    {
        QTemporaryDir home;
        QDir(home.path()).mkpath("Downloads/monkey/deep");
        const QString downloads = home.filePath("Downloads"), monkey = home.filePath("Downloads/monkey");
        Backend backend(home.path());
        backend.navigate(downloads);
        backend.chooseSort("modified");
        backend.navigate(monkey + "/deep");
        backend.chooseSort("size");
        backend.goUp();
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 900; height: 480; visible: true
                property alias cursor: folderView.currentIndex
                FolderColumns { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsSortTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        // The orders of the folders the columns show, the one shown too.
        const auto orders = [&] {
            QStringList found;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                if (model && !model->path().isEmpty())
                    found << QFileInfo(model->path()).fileName() + ":" + model->sortMode();
                for (auto *child : item->childItems())
                    walk(child);
            };
            walk(qobject_cast<QQuickWindow *>(root.get())->contentItem());
            found.removeDuplicates();
            found.sort();
            return found;
        };
        // The cursor on deep, its contents beside it in deep's order; the
        // folders above in their own.
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        root->setProperty("cursor", 0);
        QTRY_VERIFY2(orders().contains("deep:size"), qPrintable(orders().join(" ")));
        QVERIFY(orders().contains("Downloads:modified"));
        QVERIFY(orders().contains(QFileInfo(home.path()).fileName() + ":name"));
        // A choice in the folder shown reaches the columns as it's made:
        // deep keeps its own, home its own.
        backend.chooseSort("oldest");
        QStringList expected({"Downloads:modified", QFileInfo(home.path()).fileName() + ":name", "deep:size", "monkey:oldest"});
        expected.sort();
        QTRY_COMPARE(orders(), expected);
    }

    void columnsLoadAncestorsWhenFirstShown_data()
    {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("ltr") << false;
        QTest::newRow("rtl") << true;
    }

    void columnsLoadAncestorsWhenFirstShown()
    {
        QFETCH(bool, mirrored);
        QTemporaryDir home, outside;
        QVERIFY(home.isValid());
        QVERIFY(outside.isValid());
        for (int i = 0; i < 40; ++i)
            QVERIFY(QDir().mkpath(home.filePath("ahead" + QString::number(i))));
        QString deep = home.path();
        for (int depth = 0; depth < 8; ++depth) {
            deep += "/step";
            QVERIFY(QDir().mkpath(deep));
        }
        write(deep + "/last.txt", "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                property bool mirrored
                width: 783; height: 480; visible: true
                Item {
                    anchors.fill: parent
                    LayoutMirroring.enabled: mirrored
                    LayoutMirroring.childrenInherit: true
                    FolderColumns { id: columns; anchors.fill: parent }
                }
                function pick(path) { columns.startAt(path) }
                function oldest() {
                    const flick = columns.children[columns.children.length - 1]
                    flick.contentX = mirrored ? flick.contentWidth - flick.width : 0
                }
                function newest() { columns.revealEnd() }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsLazyTest.qml"));
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{"mirrored", mirrored}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto lists = [&] {
            QMap<QString, QQuickItem *> found;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                if (model && !model->path().isEmpty())
                    found.insert(model->path(), item);
                for (auto *child : item->childItems()) walk(child);
            };
            walk(window->contentItem());
            return found;
        };
        // Pick a deep place as the sidebar does: ancestors start hidden.
        QMetaObject::invokeMethod(root.get(), "pick", Q_ARG(QVariant, deep));
        backend.navigate(deep);
        QTRY_COMPARE(backend.folder()->count(), 1);
        QTRY_VERIFY(lists().size() >= 2);
        QVERIFY2(lists().size() <= 3, "hidden ancestors must not create models");
        QVERIFY(!lists().contains(home.path()));
        write(home.filePath("late.txt"), "fresh");
        QMetaObject::invokeMethod(root.get(), "oldest");
        QTRY_VERIFY(lists().contains(home.path()));
        auto *column = lists().value(home.path());
        auto *model = qobject_cast<FolderModel *>(column->property("model").value<QObject *>());
        QTRY_VERIFY(model->indexOf("late.txt") >= 0);
        QTRY_VERIFY(column->property("contentHeight").toReal() > 800);
        const auto highlighted = [&] {
            bool found = false;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->property("path").toString() == home.filePath("step") && item->property("trail").toBool()) {
                    const qreal y = item->mapToItem(column, QPointF()).y();
                    found = y >= 0 && y + item->height() <= column->height();
                }
                for (auto *child : item->childItems()) walk(child);
            };
            walk(column);
            return found;
        };
        QTRY_VERIFY(highlighted());
        column->setProperty("contentY", 300.0);
        const qreal scroll = column->property("contentY").toReal();
        QMetaObject::invokeMethod(root.get(), "newest");
        const auto offscreen = [&] {
            const qreal x = column->mapToItem(window->contentItem(), QPointF()).x();
            return x + column->width() <= 0 || x >= window->width();
        };
        QTRY_VERIFY(offscreen());
        QMetaObject::invokeMethod(root.get(), "oldest");
        QTRY_VERIFY(!offscreen());
        QTRY_COMPARE(lists().value(home.path()), column);
        QCOMPARE(column->property("contentY").toReal(), scroll);
        // The real drop handler still targets this ancestor after revealing it.
        const QString parcel = outside.filePath("parcel.txt");
        write(parcel, "parcel");
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(parcel)});
        // A file row lets the column handle the drop; a folder row would
        // correctly drop into that child instead.
        column->setProperty("contentY", column->property("contentHeight").toReal() - column->height());
        QQuickItem *fileRow = nullptr;
        const auto findFile = [&] {
            fileRow = nullptr;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->property("path").toString() == home.filePath("late.txt")) fileRow = item;
                for (auto *child : item->childItems()) walk(child);
            };
            walk(column);
            if (!fileRow) return false;
            const qreal y = fileRow->mapToItem(column, QPointF()).y();
            return y >= 0 && y + fileRow->height() <= column->height();
        };
        QTRY_VERIFY(findFile());
        const QPointF at = fileRow->mapToItem(window->contentItem(), QPointF(100, fileRow->height() / 2));
        QDragEnterEvent enter(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enter);
        QDropEvent drop(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &drop);
        QVERIFY(drop.isAccepted());
        QTRY_VERIFY(QFileInfo::exists(home.filePath("parcel.txt")));
    }

    // A name that looks like markup is drawn as written, in the list and
    // the grid alike, not as rich text that's bold and without its tags.
    void namesDrawAsPlainText()
    {
        QTemporaryDir home;
        const QString name = "<b>bold.txt";
        write(home.filePath(name), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        for (const QString &view : QStringList{"FolderList", "FolderGrid"}) {
            QQmlComponent component(&engine);
            component.setData(QString(R"(
                import QtQuick
                Window {
                    width: 900; height: 480; visible: true
                    %1 { anchors.fill: parent }
                }
            )").arg(view).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/PlainNamesTest.qml"));
            std::unique_ptr<QObject> root(component.create());
            QVERIFY2(root, qPrintable(component.errorString()));
            QList<QQuickItem *> labels;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (item->property("text").toString() == name && item->property("textFormat").isValid())
                    labels << item;
                for (auto *child : item->childItems())
                    walk(child);
            };
            QTRY_VERIFY2((labels.clear(), walk(qobject_cast<QQuickWindow *>(root.get())->contentItem()), !labels.isEmpty()),
                         qPrintable(view));
            for (QQuickItem *label : labels)
                QCOMPARE(label->property("textFormat").toInt(), int(Qt::PlainText));
        }
    }

    // A place picked in the sidebar is the first column shown, with the
    // folders above it scrolled out of sight to the left; going up shows
    // them again.
    void columnsStartAtAPlacePicked()
    {
        QTemporaryDir home;
        QDir(home.path()).mkpath("Dropbox/Audio");
        QDir(home.path()).mkpath("Work");
        const QString dropbox = home.filePath("Dropbox");
        Backend backend(home.path());
        backend.navigate(home.filePath("Work"));
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 1200; height: 480; visible: true
                FolderColumns { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
                function startAt(path) { folderView.startAt(path) }
                function scrolled() {
                    const flick = folderView.children[folderView.children.length - 1]
                    return flick.contentX
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsStartTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        const auto scrolled = [&] {
            QVariant x;
            QMetaObject::invokeMethod(root.get(), "scrolled", Q_RETURN_ARG(QVariant, x));
            return x.toReal();
        };
        // Wide enough for home, Work and more: nothing's scrolled.
        QTRY_COMPARE(backend.path(), home.filePath("Work"));
        QCOMPARE(scrolled(), 0.0);
        // Dropbox from the sidebar: home's column is out of sight.
        QMetaObject::invokeMethod(root.get(), "startAt", Q_ARG(QVariant, dropbox));
        backend.navigate(dropbox);
        QTRY_COMPARE(scrolled(), 261.0);
        // Deeper, it stays out of sight.
        backend.navigate(dropbox + "/Audio");
        QTRY_COMPARE(scrolled(), 261.0);
        // Back up to Dropbox and then home, it's shown again.
        backend.goUp();
        QTRY_COMPARE(scrolled(), 261.0);
        backend.goUp();
        QTRY_COMPARE(scrolled(), 0.0);
        // Picking where it already is starts there too.
        backend.navigate(dropbox);
        QTRY_COMPARE(scrolled(), 0.0);
        QMetaObject::invokeMethod(root.get(), "startAt", Q_ARG(QVariant, dropbox));
        QTRY_COMPARE(scrolled(), 261.0);
    }

    // A click on a folder in the last column, the one showing what's inside
    // the selected folder, goes there: the folder it's in is shown, with it
    // selected and its own contents beside it.
    void columnsClickIntoTheLastColumn()
    {
        QTemporaryDir home;
        QDir(home.path()).mkpath("Documents/Racing/2025/Le Mans");
        Backend backend(home.path());
        backend.navigate(home.filePath("Documents"));
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 1200; height: 480; visible: true
                property alias cursor: folderView.currentIndex
                readonly property string selected: folderView.selected.name || ""
                FolderColumns { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsClickTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        root->setProperty("cursor", 0);
        QTRY_COMPARE(root->property("selected").toString(), QString("Racing"));
        // home's column, Documents', then Racing's contents: 2025.
        auto *insideModel = window->findChild<FolderModel *>();
        QVERIFY(insideModel);
        QTRY_VERIFY(insideModel->path() == home.filePath("Documents/Racing")
                    && !insideModel->loading() && insideModel->rowCount() == 1);
        QQuickItem *insideRow = nullptr;
        QTRY_VERIFY((insideRow = findVisibleItem(window->contentItem(), [&](QQuickItem *item) {
            return item->property("path").toString() == home.filePath("Documents/Racing/2025")
                   && item->width() > 0 && item->height() > 0;
        })) != nullptr);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          insideRow->mapToScene(QPointF(insideRow->width() / 2, insideRow->height() / 2)).toPoint());
        QTRY_COMPARE(backend.path(), home.filePath("Documents/Racing"));
        QTRY_COMPARE(root->property("selected").toString(), QString("2025"));
    }

    // An unreadable folder's preview column says why it couldn't be read,
    // wrapped inside the column, rather than claiming "No items" like an empty one.
    void columnsPreviewShowsErrorForUnreadableFolder()
    {
        if (::geteuid() == 0)
            QSKIP("root can read chmod 000 directories");
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString empty = home.filePath("empty");
        const QString locked = home.filePath("locked");
        QVERIFY(QDir().mkdir(empty));
        QVERIFY(QDir().mkdir(locked));
        write(home.filePath("readme.txt"), "hello");
        QCOMPARE(::chmod(QFile::encodeName(locked).constData(), 0000), 0);
        const auto unlock = qScopeGuard([&] {
            ::chmod(QFile::encodeName(locked).constData(), 0755);
        });

        Backend backend(home.path());
        backend.navigate(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 900; height: 480; visible: true
                property alias cursor: folderView.currentIndex
                FolderColumns { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsUnreadableTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_COMPARE(backend.folder()->rowCount(), 3);

        const auto placeholderOf = [](QQuickItem *column) -> QQuickItem * {
            for (auto *child : column->childItems())
                if (child->property("text").isValid())
                    return child;
            return nullptr;
        };

        auto *insideModel = window->findChild<FolderModel *>();
        QVERIFY(insideModel);
        auto *insideColumn = qobject_cast<QQuickItem *>(insideModel->parent());
        QVERIFY(insideColumn);
        QQuickItem *placeholder = placeholderOf(insideColumn);
        QVERIFY(placeholder);

        // Selecting the unreadable folder shows the permission error wrapped inside the column.
        root->setProperty("cursor", backend.folder()->indexOf("locked"));
        const QString expectedError = QObject::tr("You don't have permission to open this folder.");
        QTRY_VERIFY(insideModel->path() == locked && !insideModel->loading() && insideModel->error() == expectedError);
        QVERIFY(placeholder->isVisible());
        QCOMPARE(placeholder->property("text").toString(), expectedError);
        QVERIFY(placeholder->x() >= 0);
        QVERIFY(placeholder->x() + placeholder->width() <= insideColumn->width());
        QVERIFY(placeholder->property("paintedWidth").toReal() <= placeholder->width() + 1);

        // Selecting a file clears the preview column's path and error.
        root->setProperty("cursor", backend.folder()->indexOf("readme.txt"));
        QTRY_VERIFY(insideModel->path().isEmpty());
        QVERIFY(insideModel->error().isEmpty());

        // Selecting a genuinely empty folder still shows "Empty".
        root->setProperty("cursor", backend.folder()->indexOf("empty"));
        QTRY_VERIFY(insideModel->path() == empty && !insideModel->loading());
        QVERIFY(insideModel->error().isEmpty());
        QVERIFY(placeholder->isVisible());
        QCOMPARE(placeholder->property("text").toString(), QString("Empty"));
    }

    // The list's tree: a folder opened in place lists its items under it a
    // level in, read again with the folder when anything changes; closed,
    // they go, with anything opened or selected inside.
    void folderOpensFoldersInPlace()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("alpha/inner");
        QDir(dir.path()).mkpath("beta");
        write(dir.filePath("alpha/x.txt"), "x");
        write(dir.filePath("alpha/inner/deep.txt"), "x");
        write(dir.filePath("top.txt"), "x");
        FolderModel model;
        QSignalSpy loaded(&model, &FolderModel::loaded);
        model.setPath(dir.path());
        QVERIFY(loaded.wait(3000));
        const auto names = [&] {
            QStringList list;
            for (int row = 0; row < model.count(); ++row)
                list << QString(model.get(row).value("depth").toInt() * 2, ' ') + model.get(row).value("name").toString();
            return list;
        };
        QCOMPARE(names(), QStringList({"alpha", "beta", "top.txt"}));
        QVERIFY(model.expandable());

        model.setExpanded(0, true);
        QVERIFY(model.isExpanded(0));
        QTRY_COMPARE(names(), QStringList({"alpha", "  inner", "  x.txt", "beta", "top.txt"}));
        QCOMPARE(model.parentRow(2), 0);
        QCOMPARE(model.parentRow(3), -1);
        // Only the folder's own items go by their names.
        QCOMPARE(model.indexOf("x.txt"), -1);
        QCOMPARE(model.indexOfPath(dir.filePath("alpha/x.txt")), 2);

        // A level deeper still.
        model.setExpanded(1, true);
        QTRY_COMPARE(names(), QStringList({"alpha", "  inner", "    deep.txt", "  x.txt", "beta", "top.txt"}));

        // A file added inside shows, the folder read again with it.
        write(dir.filePath("alpha/y.txt"), "y");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"alpha", "  inner", "    deep.txt", "  x.txt", "  y.txt", "beta", "top.txt"}), 3000);

        // Closed, what's inside goes, the folder opened within it and what
        // was selected there too.
        model.selectRows({2, 4});
        QCOMPARE(model.selectedCount(), 2);
        model.setExpanded(0, false);
        QCOMPARE(names(), QStringList({"alpha", "beta", "top.txt"}));
        QCOMPARE(model.selectedCount(), 0);
        model.setExpanded(0, true);
        QTRY_COMPARE(names(), QStringList({"alpha", "  inner", "  x.txt", "  y.txt", "beta", "top.txt"}));

        // Closed and opened again before its first reading is in, it lists
        // its items once, not once for each opening.
        model.setExpanded(0, false);
        model.setExpanded(0, true);
        model.setExpanded(0, false);
        model.setExpanded(0, true);
        QTRY_COMPARE(names(), QStringList({"alpha", "  inner", "  x.txt", "  y.txt", "beta", "top.txt"}));
        // Negative invariant: no stale concurrent expand reply duplicates the rows later.
        QTest::qWait(200);
        QCOMPARE(names(), QStringList({"alpha", "  inner", "  x.txt", "  y.txt", "beta", "top.txt"}));

        // One that can't be read closes again, saying why, rather than
        // looking empty.
        QSignalSpy failed(&model, &FolderModel::expandFailed);
        QVERIFY(QFile::setPermissions(dir.filePath("beta"), QFileDevice::Permissions()));
        model.setExpanded(4, true);
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(failed.last().first().toString().startsWith("beta: "));
        QVERIFY(!model.isExpanded(4));
        QCOMPARE(names(), QStringList({"alpha", "  inner", "  x.txt", "  y.txt", "beta", "top.txt"}));
        QVERIFY(QFile::setPermissions(dir.filePath("beta"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

        // Files and the folder's other views don't open.
        model.setExpanded(5, true);
        QVERIFY(!model.isExpanded(5));
        model.collapseAll();
        QCOMPARE(names(), QStringList({"alpha", "beta", "top.txt"}));

        // A search is a flat list, and nothing opens in it.
        model.setExpanded(0, true);
        QTRY_COMPARE(model.count(), 6);
        model.setQuery("x");
        QVERIFY(!model.expandable());
        QVERIFY(loaded.wait(3000));
        QVERIFY(!names().join(",").contains("  "));
        model.setQuery({});
        QVERIFY(loaded.wait(3000));
        QCOMPARE(names(), QStringList({"alpha", "beta", "top.txt"}));
    }

    void searchStartsOnItsFirstResult()
    {
        // A search lists its matches on the folder's own path, so it kept the
        // cursor's row as a re-read does, instead of starting on its first (#96).
        QTemporaryDir home, plugins;
        QVERIFY(QDir(home.path()).mkdir("files"));
        for (int i = 0; i < 12; ++i)
            write(home.filePath(QString("files/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "columns"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/SearchFirstResultTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        QVERIFY(pane);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));

        // Let the pane record the unfiltered folder before searching it.
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->count(), 12);
        const auto cursor = [&] { return pane->property("current").toMap().value("path").toString(); };
        QTRY_COMPARE(cursor(), home.filePath("files/file-00.txt"));
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(cursor(), home.filePath("files/file-05.txt"));

        // Two matches, the first of them file-10: a new query starts on its
        // first result, not on the row the cursor had.
        backend.folder()->setQuery("file-1");
        QTRY_COMPARE(backend.folder()->count(), 2);
        QTRY_COMPARE(cursor(), home.filePath("files/file-10.txt"));

        // Ending it keeps the cursor on what it found.
        backend.folder()->setQuery(QString());
        QTRY_VERIFY(!backend.folder()->loading());
        QTRY_COMPARE(cursor(), home.filePath("files/file-10.txt"));
    }

    void newFolderInAnEarlierColumnAsksItsName()
    {
        // The columns view makes a folder in whichever column was right-
        // clicked, not only the one the pane is in; it's named all the same.
        QTemporaryDir home, plugins;
        QVERIFY(QDir(home.path()).mkdir("inner"));
        Backend backend(home.filePath("inner"));
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "columns"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/NewFolderNameTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *pane = root->property("paneItem").value<QObject *>();
        QVERIFY(pane);
        QVERIFY(!pane->property("asking").toBool());

        QVERIFY(QMetaObject::invokeMethod(pane, "openNewFolder", Q_ARG(QVariant, home.path())));
        QTRY_VERIFY(pane->property("asking").toBool());
        // Ask-then-create: nothing is made on disk until accepted.
        QVERIFY(!QFileInfo::exists(home.filePath("Untitled Folder")));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(QFileInfo(home.filePath("Untitled Folder")).isDir());
        QVERIFY(!QFileInfo::exists(home.filePath("inner/Untitled Folder")));
    }

    void folderPaneKeysAreNotBoundTwice()
    {
        // Two shortcuts on one key, both on, make Qt call neither: the key
        // does nothing. A standard key can carry more than its usual one
        // (Cut is Shift+Delete too on Linux), so they count as theirs.
        QFile qml(QFINDTESTDATA("../src/FolderPane.qml"));
        QVERIFY(qml.open(QIODevice::ReadOnly));
        const QRegularExpression shortcut("^\\s*Shortcut \\{ sequences?: \\[?(.*?)\\]?; enabled: ");
        const QRegularExpression item("\"([^\"]+)\"|StandardKey\\.(\\w+)");
        const QMetaEnum standard = QMetaEnum::fromType<QKeySequence::StandardKey>();
        QHash<QKeySequence, QString> bound;
        int count = 0;
        for (const QString &line : QString::fromUtf8(qml.readAll()).split('\n')) {
            const auto found = shortcut.match(line);
            if (!found.hasMatch())
                continue;
            for (auto it = item.globalMatch(found.captured(1)); it.hasNext();) {
                const auto key = it.next();
                const QList<QKeySequence> sequences = key.captured(1).isEmpty()
                    ? QKeySequence::keyBindings(QKeySequence::StandardKey(standard.keyToValue(key.captured(2).toLatin1())))
                    : QList<QKeySequence>{QKeySequence(key.captured(1))};
                for (const QKeySequence &sequence : sequences) {
                    QVERIFY2(!bound.contains(sequence),
                             qPrintable(sequence.toString() + " is bound by both " + bound.value(sequence) + " and " + line.trimmed()));
                    bound.insert(sequence, line.trimmed());
                    ++count;
                }
            }
        }
        QVERIFY(count > 30);
        QVERIFY(bound.contains(QKeySequence("Shift+Del")));
    }

    void cutItemsDrawDimmerInEveryView()
    {
        QTemporaryDir home;
        write(home.filePath("cut.txt"), "x");
        write(home.filePath("kept.txt"), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap()}});
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Window { width: 1000; height: 600; visible: true\n"
                          "    property string view\n"
                          "    Loader { id: loader; anchors.fill: parent; source: view + '.qml' }\n"
                          "    function dim(name) {\n"
                          "        const find = item => {\n"
                          "            if (item instanceof Text && item.text === name) return item\n"
                          "            for (const child of Array.from(item.children).concat(item.contentItem ? [item.contentItem] : [])) {\n"
                          "                const found = find(child); if (found) return found }\n"
                          "            return null }\n"
                          "        const text = find(loader.item)\n"
                          "        return text ? '' + text.color === '' + theme.secondaryForeground : 'not shown'\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/CutViewsTest.qml"));
        // The columns make a model for each folder on the way, as main() lets them.
        const auto dim = [](QObject *window, const QString &name) {
            QVariant result;
            QMetaObject::invokeMethod(window, "dim", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, name));
            return result.toString();
        };
        // Drawn dimmer at once in each view, and bright again once a copy takes the clipboard.
        fileOps.cut({home.filePath("cut.txt")});
        std::vector<std::unique_ptr<QObject>> windows;
        for (const char *view : {"FolderGrid", "FolderList", "FolderColumns"}) {
            windows.emplace_back(component.createWithInitialProperties({{"view", view}}));
            QVERIFY2(windows.back(), qPrintable(component.errorString()));
            QTRY_COMPARE(dim(windows.back().get(), "cut.txt"), QString("true"));
            QTRY_COMPARE(dim(windows.back().get(), "kept.txt"), QString("false"));
        }
        fileOps.copy({home.filePath("cut.txt")});
        for (const auto &window : windows)
            QTRY_COMPARE(dim(window.get(), "cut.txt"), QString("false"));
    }

    void folderDropRefusesWhatAFolderOverItRefuses()
    {
        // The view's backdrop takes drops on empty space into its folder, ~,
        // while a folder item over it takes drops on itself. A folder item
        // that refuses one (here ~/project, which install is already in)
        // mustn't let it fall through to ~, which moved install up there.
        QTemporaryDir home;
        QDir(home.path()).mkpath("project/install");
        FileOps ops;
        const std::unique_ptr<QQmlPropertyMap> theme(QQmlPropertyMap::create());
        theme->insert("accent", QColor(Qt::blue));
        theme->insert("radius", 0);
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("fileOps", &ops);
        engine.rootContext()->setContextProperty("theme", theme.get());
        engine.rootContext()->setContextProperty("home", home.path());
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Window {\n"
                          "    width: 200; height: 200; visible: true\n"
                          "    FolderDrop { anchors.fill: parent; z: -1; folder: home; items: list }\n"
                          "    ListView {\n"
                          "        id: list; anchors.fill: parent; model: 1\n"
                          "        delegate: DropArea {\n"
                          "            readonly property bool isDir: true\n"
                          "            width: 200; height: 40\n"
                          "            onEntered: (drag) => { drag.accepted = fileOps.canDrop(drag.urls, home + '/project') }\n"
                          "        }\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(QFINDTESTDATA("../src/FolderDrop.qml") + ".test.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(home.filePath("project/install"))});
        const auto dropAt = [&](QPointF at) {
            QDragEnterEvent enter(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
            QGuiApplication::sendEvent(window, &enter);
            QDropEvent drop(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
            QGuiApplication::sendEvent(window, &drop);
            return drop.isAccepted();
        };
        QSignalSpy done(&ops, &FileOps::done);
        QVERIFY(!dropAt({100, 20}));
        // Negative invariant: refused drop must not fall through to ~ or emit done.
        QTest::qWait(200);
        QCOMPARE(done.count(), 0);
        QVERIFY(QFileInfo(home.filePath("project/install")).isDir());

        // On empty space, it lands in ~.
        QVERIFY(dropAt({100, 150}));
        QVERIFY(done.wait(3000));
        QVERIFY(QFileInfo(home.filePath("install")).isDir());
    }

    void fileMenuDrawsNoLinesTogetherInTheTrash()
    {
        QTemporaryDir data, home;
        const auto restore = dataHomeAt(data.path());
        QVERIFY(QDir().mkpath(data.filePath("Trash/files/folder")));
        QVERIFY(QDir().mkpath(data.filePath("Trash/info")));
        write(data.filePath("Trash/files/notes.txt"), "x");
        Plugins plugins("en", {}, home.filePath("folio.conf"));
        Backend backend(home.path());
        backend.setPlugins(&plugins);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &plugins);
        Places places(home.path());
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        QQmlComponent component(&engine);
        // What shows, with a line as "-".
        component.setData("import QtQuick\n"
                          "Window {\n"
                          "    width: 800; height: 600; visible: true\n"
                          "    FileMenu { id: menu }\n"
                          "    function entries(target, folder) {\n"
                          "        menu.show(target, folder)\n"
                          "        const shown = []\n"
                          "        for (let i = 0; i < menu.count; ++i) {\n"
                          "            const entry = menu.itemAt(i)\n"
                          "            if (entry && entry.visible) shown.push(entry.text || (entry.subMenu ? entry.subMenu.title : '-'))\n"
                          "        }\n"
                          "        menu.close()\n"
                          "        return shown.join(' ')\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/FileMenuTest.qml"));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        const QString trash = data.filePath("Trash/files");
        const auto entries = [&](const QString &name, bool isDir) {
            QVariant shown;
            const QVariant target = QVariantMap{{"path", trash + "/" + name}, {"name", name}, {"isDir", isDir}};
            QMetaObject::invokeMethod(window.get(), "entries", Q_RETURN_ARG(QVariant, shown),
                                      Q_ARG(QVariant, target), Q_ARG(QVariant, trash));
            return shown.toString();
        };
        // A file and a folder in the trash: one line before Delete…, and no terminal.
        for (const auto &[name, isDir] : {std::pair{QString("notes.txt"), false}, std::pair{QString("folder"), true}}) {
            const QString shown = entries(name, isDir);
            QVERIFY2(shown.endsWith("Copy Path - Delete…") && !shown.contains("- -"), qPrintable(shown));
            QVERIFY2(!shown.contains("Open Terminal Here"), qPrintable(shown));
        }
    }

    void fileMenuPutsPluginActionsBeforeShare()
    {
        QTemporaryDir home, folder;
        write(home.filePath("notes.txt"), "x");
        write(home.filePath("photo.png"), "x");
        writePlugin(folder.path(), "git", R"({"folio": 1, "actions": [
            {"id": "link", "label": "Copy Git Link", "types": ["text/plain"], "command": ["true"]},
            {"id": "mail", "label": "Mail", "menu": "share", "command": ["true"]}]})");
        writePlugin(folder.path(), "hosts", R"({"folio": 1, "poll": {"command": ["./poll"], "every": 86400},
            "actions": [{"id": "copy", "label": "Copy To", "to": "items", "command": ["true"]}]})",
                    {{"poll", "#!/bin/sh\necho '{\"items\": [{\"id\": \"nas\", \"name\": \"nas\"}]}'\n"}});
        Plugins plugins("en", {folder.path()}, home.filePath("folio.conf"));
        QTRY_COMPARE(plugins.actionsFor({home.filePath("notes.txt")}).size(), 3);
        Backend backend(home.path());
        backend.setPlugins(&plugins);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &plugins);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Window {\n"
                          "    width: 800; height: 600; visible: true\n"
                          "    FileMenu { id: menu }\n"
                          "    function entries(path, mime) {\n"
                          "        menu.show({ path: path, name: path.split('/').pop(), isDir: false, mime: mime },\n"
                          "                  path.replace(/\\/[^\\/]*$/, ''))\n"
                          "        const shown = []\n"
                          "        for (let i = 0; i < menu.count; ++i) {\n"
                          "            const entry = menu.itemAt(i)\n"
                          "            if (entry.visible && entry.text) shown.push(entry.text)\n"
                          "        }\n"
                          "        menu.close()\n"
                          "        return shown\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/FileMenuTest.qml"));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        auto around = [&](const QString &name, const QString &mime) {
            QVariant shown;
            QMetaObject::invokeMethod(window.get(), "entries", Q_RETURN_ARG(QVariant, shown),
                                      Q_ARG(QVariant, home.filePath(name)), Q_ARG(QVariant, mime));
            // What comes between Compress and Share.
            const QStringList all = shown.toStringList();
            const qsizetype from = all.indexOf("Compress"), to = all.indexOf("Share");
            return from < 0 || to < from ? all : all.mid(from + 1, to - from - 1);
        };
        // Make Executable (they're our own files), then plain entries, then
        // submenus, together after Compress and before Share, and in that
        // order again however often the menu opens.
        QCOMPARE(around("notes.txt", "text/plain"), QStringList({"Make Executable", "Copy Git Link", "Copy To"}));
        QCOMPARE(around("photo.png", "image/png"), QStringList({"Make Executable", "Copy To"}));
        QCOMPARE(around("notes.txt", "text/plain"), QStringList({"Make Executable", "Copy Git Link", "Copy To"}));
    }

    void openWithDialogPicksAnyAppAndNarrowsByTyping()
    {
        // Other Application… offers every app that takes a file, not only
        // those claiming the type: the type's own come first, the default on
        // top, and typing narrows the list to the one being looked for.
        QTemporaryDir dir;
        Theme baseTheme(dir.filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("baseTheme", &baseTheme);
        QQmlComponent themeComp(&engine);
        themeComp.setData(R"(
            import QtQuick
            QtObject {
                property real textScale: 1.0
                readonly property string fontFamily: baseTheme.fontFamily
                readonly property int radius: baseTheme.radius
                readonly property color accent: baseTheme.accent
                readonly property color accentForeground: baseTheme.accentForeground
                readonly property color background: baseTheme.background
                readonly property color darkBackground: baseTheme.darkBackground
                readonly property color foreground: baseTheme.foreground
                readonly property color brightForeground: baseTheme.brightForeground
                readonly property color secondaryForeground: baseTheme.secondaryForeground
                readonly property color red: baseTheme.red
            }
        )", QUrl("file:///MockTheme.qml"));
        std::unique_ptr<QObject> mockTheme(themeComp.create());
        QVERIFY2(mockTheme, qPrintable(themeComp.errorString()));
        engine.rootContext()->setContextProperty("theme", mockTheme.get());
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", ""}});
        // What the machine has: the type's own default first, then the rest by name.
        const QJSValue ops = engine.evaluate(R"(
            (() => {
                const opened = []
                const queries = []
                return {
                    opened,
                    queries,
                    allApps: (path, mime) => {
                        queries.push([path, mime])
                        return [{ id: "editor", name: "Zebra", isDefault: true },
                                { id: "alpha", name: "Alpha" },
                                { id: "viewer", name: "Viewer" }]
                    },
                    openWith: (path, id) => opened.push([path, id])
                }
            })()
        )");
        engine.rootContext()->setContextProperty("fileOps", QVariant::fromValue(ops));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 640; height: 800; visible: true
                OpenWithDialog { id: dialog; objectName: "dialog"; anchors.fill: parent }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/OpenWithDialogTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowFocused(window));
        auto *dialog = window->findChild<QQuickItem *>("dialog");
        QVERIFY(dialog);

        const QString path = dir.filePath("report.notes");
        const auto open = [&] {
            QVERIFY(QMetaObject::invokeMethod(dialog, "open", Q_ARG(QVariant, path), Q_ARG(QVariant, QString("text/plain"))));
            QCoreApplication::processEvents();
        };
        const auto names = [&] {
            QStringList shown;
            for (const QVariant &app : dialog->property("shown").toList())
                shown << app.toMap().value("name").toString();
            return shown;
        };
        const QJSValue opened = ops.property("opened");
        const QJSValue queries = ops.property("queries");
        const auto lastOpened = [&] {
            const QJSValue call = opened.property(opened.property("length").toInt() - 1);
            return QStringList{call.property(0).toString(), call.property(1).toString()};
        };
        const auto findOpenButton = [&]() -> QQuickItem * {
            for (QQuickItem *item : dialog->findChildren<QQuickItem *>())
                if (item->property("text").toString() == "Open")
                    return item;
            return nullptr;
        };
        const auto type = [&](const char *text) {
            for (const char *p = text; *p; ++p)
                QTest::keyClick(window, *p);
        };

        // Everything installed is there, the type's app first and the default
        // on top, and Return takes the default as Open does.
        open();
        QCOMPARE(queries.property("length").toInt(), 1);
        QCOMPARE(queries.property(0).property(0).toString(), path);
        QCOMPARE(queries.property(0).property(1).toString(), QString("text/plain"));
        QCOMPARE(names(), QStringList({"Zebra", "Alpha", "Viewer"}));
        QQuickItem *openButton = findOpenButton();
        QVERIFY(openButton);
        QVERIFY(openButton->isEnabled());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(lastOpened(), QStringList({path, "editor"}));
        QVERIFY(!dialog->isVisible());
        QVERIFY(dialog->property("path").toString().isEmpty());

        // An app that doesn't claim the type is found by typing its name, and
        // Return opens it.
        open();
        type("view");
        QCOMPARE(names(), QStringList({"Viewer"}));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(lastOpened(), QStringList({path, "viewer"}));
        QVERIFY(!dialog->isVisible());

        // Nothing matches: Open disables, Return does nothing, Escape closes,
        // and the next dialog starts with no query left over.
        open();
        QCOMPARE(names(), QStringList({"Zebra", "Alpha", "Viewer"}));
        type("nothing");
        QVERIFY(names().isEmpty());
        QVERIFY(!openButton->isEnabled());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(opened.property("length").toInt(), 2);
        QVERIFY(dialog->isVisible());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!dialog->isVisible());

        // Tab moves the keyboard to the buttons, as in every dialog, rather
        // than picking the next app; Shift+Tab brings it back to the field.
        open();
        QQuickItem *field = window->activeFocusItem();
        QVERIFY(field);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(dialog->property("current").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem()->property("text").toString(), QString("Cancel"));
        QCOMPARE(dialog->property("current").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(window->activeFocusItem(), field);

        // Row height scales with theme.textScale so 2.0x text never clips.
        QCOMPARE(dialog->property("rowHeight").toInt(), 34);
        mockTheme->setProperty("textScale", 2.0);
        QCoreApplication::processEvents();
        QCOMPARE(dialog->property("rowHeight").toInt(), 68);
        QQuickItem *listView = nullptr;
        for (QQuickItem *item : dialog->findChildren<QQuickItem *>()) {
            if (item->inherits("QQuickListView")) {
                listView = item;
                break;
            }
        }
        QVERIFY(listView);
        QTRY_COMPARE(listView->height(), 204.0);
        QMetaObject::invokeMethod(listView, "forceLayout");
        for (int i = 0; i < 3; ++i) {
            QQuickItem *row = nullptr;
            QVERIFY(QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i)));
            QVERIFY2(row, qPrintable(QString("null row at i=%1 count=%2 listH=%3").arg(i).arg(listView->property("count").toInt()).arg(listView->height())));
            QCOMPARE(row->height(), 68.0);
            QQuickItem *label = nullptr;
            for (QQuickItem *child : row->childItems()) {
                if (child->inherits("QQuickText")) {
                    label = child;
                    break;
                }
            }
            QVERIFY(label);
            QVERIFY2(row->height() >= label->implicitHeight(),
                     qPrintable(QString("row %1 height %2 < text implicitHeight %3")
                                    .arg(i).arg(row->height()).arg(label->implicitHeight())));
        }
    }

    void fileMenuOffersOtherAppsForFilesAndFolders()
    {
        // Open With is on a folder's menu as it is on a file's, so a project
        // opens in an editor from the folder itself, and the submenu puts the
        // type's apps above the separator and Other Application…, while broken
        // symlinks hide Open With altogether.
        QTemporaryDir dir;
        Theme theme(dir.filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", ""}});
        const QJSValue fileOps = engine.evaluate(R"(({
            inTrash: () => false,
            appsFor: (path, mime) => mime === "text/plain"
                ? [{ id: "alpha", name: "Alpha", isDefault: true }, { id: "beta", name: "Beta", isDefault: false }]
                : [],
            undoName: "",
            canPaste: false, shiftHeld: () => false, canBurn: () => false,
            burnTargets: () => [], canSetExecutable: () => false, executable: () => false,
            canExtract: () => false, openWith: () => {}, defaultAppName: () => "", open: () => {}
        }))");
        const QJSValue backend = engine.evaluate("({ path: '/home/x', details: {}, folder: { showHidden: false } })");
        const QJSValue plugins = engine.evaluate("({ actionsFor: () => [] })");
        const QJSValue places = engine.evaluate("({ isPinned: () => false, hiddenFromHome: () => false })");
        engine.rootContext()->setContextProperty("fileOps", QVariant::fromValue(fileOps));
        engine.rootContext()->setContextProperty("backend", QVariant::fromValue(backend));
        engine.rootContext()->setContextProperty("plugins", QVariant::fromValue(plugins));
        engine.rootContext()->setContextProperty("places", QVariant::fromValue(places));
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 800; height: 600; visible: true
                property var asked: []
                FileMenu { id: menu }
                Connections {
                    target: menu
                    function onOpenWithRequested(path, mime) { asked = [path, mime] }
                }
                function other(target) {
                    menu.show(target, target.path.replace(/\/[^\/]*$/, ''))
                    let found = null
                    for (let i = 0; i < menu.count; ++i) {
                        const entry = menu.itemAt(i)
                        if (entry && entry.subMenu && entry.subMenu.title === "Open With") {
                            found = { shown: entry.shown, items: [] }
                            for (let j = 0; j < entry.subMenu.count; ++j) {
                                const sub = entry.subMenu.itemAt(j)
                                if (sub && sub.shown)
                                    found.items.push(sub.text || "")
                            }
                            if (target.trigger)
                                for (let j = 0; j < entry.subMenu.count; ++j)
                                    if (entry.subMenu.itemAt(j).text === "Other Application…")
                                        entry.subMenu.itemAt(j).triggered()
                        }
                    }
                    menu.close()
                    return found
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/FileMenuOpenWithTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto other = [&](const QString &path, bool isDir, const QString &mime, bool trigger) {
            QVariant found;
            const QVariant target = QVariantMap{{"path", path}, {"name", QFileInfo(path).fileName()},
                                                {"isDir", isDir}, {"mime", mime}, {"trigger", trigger}};
            QMetaObject::invokeMethod(root.get(), "other", Q_RETURN_ARG(QVariant, found), Q_ARG(QVariant, target));
            return found.toMap();
        };

        // File with claiming apps: apps appear above the separator and Other Application….
        const QVariantMap textFound = other("/home/x/notes.txt", false, "text/plain", false);
        QVERIFY(textFound.value("shown").toBool());
        QCOMPARE(textFound.value("items").toStringList(),
                 QStringList({"Alpha (default)", "Beta", "", "Other Application…"}));

        // Folder with no claiming apps: separator stays hidden and Other Application… is offered.
        const QVariantMap dirFound = other("/home/x/project", true, "inode/directory", false);
        QVERIFY(dirFound.value("shown").toBool());
        QCOMPARE(dirFound.value("items").toStringList(), QStringList({"Other Application…"}));

        // Broken or looping symlink: Open With is hidden.
        const QVariantMap linkFound = other("/home/x/broken.txt", false, "inode/symlink", false);
        QVERIFY(!linkFound.value("shown").toBool());

        // The folder's own type goes with it, so the dialog can ask for the
        // apps that claim one before the rest.
        other("/home/x/project", true, "inode/directory", true);
        const QVariantList asked = root->property("asked").toList();
        QCOMPARE(asked.value(0).toString(), QString("/home/x/project"));
        QCOMPARE(asked.value(1).toString(), QString("inode/directory"));
    }

    void fileMenuFromKeyboardActsOnFullSelection()
    {
        QTemporaryDir home, plugins;
        QVERIFY(QDir(home.path()).mkdir("files"));
        write(home.filePath("files/alpha.txt"), "a");
        write(home.filePath("files/beta.txt"), "b");
        write(home.filePath("files/gamma.txt"), "c");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "list"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/KeyboardMenuSelectionTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        QVERIFY(pane);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));

        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->count(), 3);
        const QString alpha = home.filePath("files/alpha.txt");
        const QString beta = home.filePath("files/beta.txt");
        const QString gamma = home.filePath("files/gamma.txt");
        QTRY_COMPARE(pane->property("current").toMap().value("path").toString(), alpha);

        const auto findMenu = [&]() -> QObject * {
            for (QObject *child : pane->findChildren<QObject *>())
                if (child->metaObject()->indexOfProperty("forSelection") >= 0)
                    return child;
            return nullptr;
        };

        // Single-selected item: Alt+Return opens the menu for just that file.
        QCOMPARE(backend.folder()->selectedCount(), 1);
        QTest::keyClick(window, Qt::Key_Return, Qt::AltModifier);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = findMenu()) && menu->property("visible").toBool());
        QCOMPARE(menu->property("forSelection").toBool(), false);
        QCOMPARE(menu->property("paths").toStringList(), QStringList({alpha}));
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());

        // Multi-select two files with Shift+Down, then press Alt+Return:
        // the menu must act on both selected files, not only the current item.
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTRY_COMPARE(backend.folder()->selectedCount(), 2);
        QTest::keyClick(window, Qt::Key_Return, Qt::AltModifier);
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("forSelection").toBool(), true);
        QCOMPARE(menu->property("paths").toStringList(), QStringList({alpha, beta}));
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());

        // Extending the selection to a third file is picked up on the next Alt+Return.
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTRY_COMPARE(backend.folder()->selectedCount(), 3);
        QTest::keyClick(window, Qt::Key_Return, Qt::AltModifier);
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("forSelection").toBool(), true);
        QCOMPARE(menu->property("paths").toStringList(), QStringList({alpha, beta, gamma}));
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    }

    void fileMenuKeepsItsParentAfterOpeningNearATransientItem()
    {
        QTemporaryDir home, pluginsDir;
        write(home.filePath("alpha.txt"), "a");
        Plugins plugins("en", {pluginsDir.path()}, home.filePath("folio.conf"));
        Backend backend(home.path());
        backend.setPlugins(&plugins);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Places places(home.path());
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &plugins);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 800; height: 1000; visible: true
                Item {
                    id: menuHost
                    objectName: "menuHost"
                    FileMenu { id: menu; objectName: "menu" }
                }
                Loader {
                    id: delegateLoader
                    active: true
                    sourceComponent: Item {
                        objectName: "transientAnchor"
                        x: 40; y: 60; width: 300; height: 32
                    }
                }
                function openNear(target, folder) { menu.show(target, folder, delegateLoader.item, null) }
                function openAt(target, folder, x, y) { menu.show(target, folder, null, Qt.point(x, y)) }
                function destroyAnchor() { delegateLoader.active = false }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/FileMenuParentTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *menuHost = root->findChild<QQuickItem *>("menuHost");
        auto *menu = root->findChild<QObject *>("menu");
        QPointer<QQuickItem> anchor = root->findChild<QQuickItem *>("transientAnchor");
        QVERIFY(menuHost && menu && anchor);
        QCOMPARE(menu->property("parent").value<QQuickItem *>(), menuHost);

        const QVariantMap target{
            {"path", home.filePath("alpha.txt")},
            {"name", "alpha.txt"},
            {"isDir", false},
            {"mime", "text/plain"},
        };

        // Opening near a transient item must not reparent the menu onto it.
        QVERIFY(QMetaObject::invokeMethod(root.get(), "openNear",
                                          Q_ARG(QVariant, target), Q_ARG(QVariant, home.path())));
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("parent").value<QQuickItem *>(), menuHost);
        QCOMPARE(menu->property("x").toReal(), 160.0);
        QCOMPARE(menu->property("y").toReal(), 76.0);
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());

        // Destroying the transient anchor leaves the menu's parent intact so a
        // later right-click open (`at`) still works cleanly.
        QVERIFY(QMetaObject::invokeMethod(root.get(), "destroyAnchor"));
        QTRY_VERIFY(anchor.isNull());
        QCOMPARE(menu->property("parent").value<QQuickItem *>(), menuHost);

        QVERIFY(QMetaObject::invokeMethod(root.get(), "openAt",
                                          Q_ARG(QVariant, target), Q_ARG(QVariant, home.path()),
                                          Q_ARG(QVariant, 200.0), Q_ARG(QVariant, 150.0)));
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("parent").value<QQuickItem *>(), menuHost);
        QCOMPARE(menu->property("x").toReal(), 200.0);
        QCOMPARE(menu->property("y").toReal(), 150.0);
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
    }

    void dialogsKeepTheKeyboard()
    {
        // Tab goes round a dialog's own buttons, never on to one behind
        // it, and Return presses the button Tab has reached.
        QTemporaryDir home;
        Theme theme(home.filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Window {\n"
                          "    width: 800; height: 600; visible: true\n"
                          "    property string answer\n"
                          "    PlainButton { text: 'Behind' }\n"
                          "    ConfirmDialog { id: dialog; anchors.fill: parent }\n"
                          "    function ask() { answer = ''; dialog.ask('Empty?', 'For good.', 'Empty', () => answer = 'emptied') }\n"
                          "    readonly property bool asking: dialog.visible\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/ConfirmDialogTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowFocused(window));
        const auto focused = [&] { return window->activeFocusItem() ? window->activeFocusItem()->property("text").toString() : QString(); };

        QMetaObject::invokeMethod(window, "ask");
        QCOMPARE(focused(), QString("Empty"));
        for (const QString next : {"Cancel", "Empty", "Cancel"}) {
            QTest::keyClick(window, Qt::Key_Tab);
            QCOMPARE(focused(), next);
        }
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(focused(), QString("Empty"));
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(!window->property("asking").toBool());
        QCOMPARE(window->property("answer").toString(), QString());

        QMetaObject::invokeMethod(window, "ask");
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(window->property("answer").toString(), QString("emptied"));

        QMetaObject::invokeMethod(window, "ask");
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!window->property("asking").toBool());
        QCOMPARE(window->property("answer").toString(), QString());
    }

    void folderKeyboardScrolls_data()
    {
        QTest::addColumn<QString>("viewType");
        QTest::newRow("grid") << QString("FolderGrid");
        QTest::newRow("list") << QString("FolderList");
        QTest::newRow("columns") << QString("FolderColumns");
    }

    void folderKeyboardScrolls()
    {
        QFETCH(QString, viewType);
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkdir("files"));
        QVERIFY(QDir(home.path()).mkdir("empty"));
        for (int i = 0; i < 80; ++i)
            write(home.filePath(QString("files/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->rowCount(), 80);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 600; height: 480; visible: true
                property alias cursor: folderView.currentIndex
                %1 { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
                function letGo() { folderView.letGo() }
                function cursorInView() {
                    const item = folderView.menuAnchor()
                    const y = item ? item.mapToItem(null, 0, 0).y : -1
                    return y >= 0 && y + item.height <= height
                }
            }
        )").arg(viewType).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/KeyboardScrollTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        const auto cursorInView = [&] {
            QVariant inView;
            QMetaObject::invokeMethod(root.get(), "cursorInView", Q_RETURN_ARG(QVariant, inView));
            return inView.toBool();
        };
        // Thirty presses take the cursor well past the fold in every view.
        for (int i = 0; i < 30; ++i) {
            QTest::keyClick(window, Qt::Key_Down);
            QTRY_VERIFY(cursorInView());
        }
        QVERIFY(root->property("cursor").toInt() >= 29);

        // Page Down moves a screenful (more than one row, keeping the
        // cursor in sight), Page Up as far back, and both stop at the ends.
        root->setProperty("cursor", 0);
        QTRY_VERIFY(cursorInView());
        const int before = 0;
        QTest::keyClick(window, Qt::Key_PageDown);
        const int paged = root->property("cursor").toInt() - before;
        QVERIFY2(paged > 1, qPrintable(QString::number(paged)));
        QTRY_VERIFY(cursorInView());
        QCOMPARE(backend.folder()->selectedCount(), 1);
        QTest::keyClick(window, Qt::Key_PageUp);
        QCOMPARE(root->property("cursor").toInt(), before);
        QTRY_VERIFY(cursorInView());
        for (int i = 0; i < 80; ++i)
            QTest::keyClick(window, Qt::Key_PageDown);
        QCOMPARE(root->property("cursor").toInt(), 79);
        // With Shift, it selects the way there.
        QTest::keyClick(window, Qt::Key_PageUp, Qt::ShiftModifier);
        QCOMPARE(backend.folder()->selectedCount(), paged + 1);
        for (int i = 0; i < 80; ++i)
            QTest::keyClick(window, Qt::Key_PageUp);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QTRY_VERIFY(cursorInView());

        // Let go of (a click on empty space), Shift+Page Down selects from
        // the first item on, and again keeps what it selected.
        QMetaObject::invokeMethod(root.get(), "letGo");
        QCOMPARE(root->property("cursor").toInt(), -1);
        QTest::keyClick(window, Qt::Key_PageDown, Qt::ShiftModifier);
        QTest::keyClick(window, Qt::Key_PageDown, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), 2 * paged);
        QCOMPARE(backend.folder()->selectedCount(), 2 * paged + 1);

        // Home and End jump to the first and last items; with Shift they extend
        // the selection from the anchor.
        FolderModel *folder = backend.folder();
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(root->property("cursor").toInt(), 79);
        QCOMPARE(folder->selectedCount(), 1);
        QVERIFY(folder->isSelected(79));
        QTRY_VERIFY(cursorInView());

        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 1);
        QVERIFY(folder->isSelected(0));
        QTRY_VERIFY(cursorInView());

        root->setProperty("cursor", 10);
        QTest::keyClick(window, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), 79);
        QCOMPARE(folder->selectedCount(), 70);
        QVERIFY(!folder->isSelected(9));
        QVERIFY(folder->isSelected(10));
        QVERIFY(folder->isSelected(79));
        QTRY_VERIFY(cursorInView());

        QTest::keyClick(window, Qt::Key_Home, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 11);
        QVERIFY(folder->isSelected(0));
        QVERIFY(folder->isSelected(10));
        QVERIFY(!folder->isSelected(11));
        QTRY_VERIFY(cursorInView());

        // Already at 0 with a range selected, Home collapses the selection to 0.
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 1);
        QVERIFY(folder->isSelected(0));
        QTRY_VERIFY(cursorInView());

        // With no cursor, Shift+End selects from the first item to the last.
        QMetaObject::invokeMethod(root.get(), "letGo");
        QTest::keyClick(window, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), 79);
        QCOMPARE(folder->selectedCount(), 80);

        // Modified Home/End (Ctrl+Home, Ctrl+End) are left alone.
        root->setProperty("cursor", 10);
        QTest::keyClick(window, Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 10);
        QTest::keyClick(window, Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 10);

        // Empty folder: Home and End stay harmless.
        backend.navigate(home.filePath("empty"));
        QTRY_COMPARE(folder->rowCount(), 0);
        QMetaObject::invokeMethod(root.get(), "letGo");
        QTest::keyClick(window, Qt::Key_Home);
        QTest::keyClick(window, Qt::Key_End);
        QTest::keyClick(window, Qt::Key_Home, Qt::ShiftModifier);
        QTest::keyClick(window, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(folder->selectedCount(), 0);
    }

    void altHomeStillGoesHomeInFolderPane_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("columns") << QString("columns");
        QTest::newRow("list") << QString("list");
        QTest::newRow("grid") << QString("grid");
    }

    void altHomeStillGoesHomeInFolderPane()
    {
        QFETCH(QString, mode);
        QTemporaryDir home, plugins;
        QVERIFY(QDir(home.path()).mkdir("sub"));
        for (int i = 0; i < 10; ++i)
            write(home.filePath(QString("sub/item-%1.txt").arg(i)), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "%1"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )").arg(mode).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/AltHomeTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        backend.navigate(home.filePath("sub"));
        QTRY_COMPARE(backend.folder()->count(), 10);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));

        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(pane->property("currentIndex").toInt(), 9);

        // Alt+Home must still trigger FolderPane's Go Home shortcut.
        QTest::keyClick(window, Qt::Key_Home, Qt::AltModifier);
        QTRY_COMPARE(backend.path(), home.path());
    }

    // The list's keys for its tree, as the Finder's: → opens a folder in
    // place, then steps into it; ← steps back out to the folder, closes it,
    // and from the top goes up a folder. A click on a folder's arrow opens
    // or closes it.
    void listWalksItsTree()
    {
        QTemporaryDir home;
        QDir(home.path()).mkpath("files/alpha");
        write(home.filePath("files/alpha/inside.txt"), "x");
        write(home.filePath("files/beside.txt"), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 700; height: 300; visible: true
                property alias cursor: folderView.currentIndex
                FolderList { id: folderView; anchors.fill: parent; Component.onCompleted: focusView() }
                function clickRow(row, modifiers) { folderView.itemAtIndex(row).clicked(modifiers) }
                function letGo() { folderView.letGo() }
                function hasRow(row) { return folderView.itemAtIndex(row) !== null }
                function rowPath(row) { const it = folderView.itemAtIndex(row); return it ? it.path : "" }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ListTreeTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        FolderModel *folder = backend.folder();
        root->setProperty("cursor", 0);

        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(folder->rowCount(), 3);
        QVERIFY(folder->isExpanded(0));
        QCOMPARE(root->property("cursor").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(root->property("cursor").toInt(), 1);
        QCOMPARE(folder->get(1).value("name").toString(), QString("inside.txt"));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(folder->rowCount(), 2);
        QVERIFY(!folder->isExpanded(0));
        QCOMPARE(backend.path(), home.filePath("files"));

        // The arrow, at the row's start, opens it too, without moving into it.
        QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(13, 16));
        QTRY_COMPARE(folder->rowCount(), 3);
        QCOMPARE(backend.path(), home.filePath("files"));
        QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(13, 16));
        QTRY_COMPARE(folder->rowCount(), 2);

        // From the top, ← goes up a folder, as before.
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(backend.path(), home.path());

        // Rows a folder opening lists above the cursor move its row, not
        // the cursor: what's selected stays selected.
        backend.navigate(home.filePath("files"));
        QTRY_VERIFY(!folder->loading() && folder->rowCount() == 2);
        QTRY_VERIFY([&] {
            QVariant ready;
            QMetaObject::invokeMethod(root.get(), "hasRow", Q_RETURN_ARG(QVariant, ready), Q_ARG(QVariant, 1));
            return ready.toBool();
        }());
        root->setProperty("cursor", 1);
        folder->selectRange(0, 1, false);
        QCOMPARE(folder->selectedCount(), 2);
        folder->setExpanded(0, true);
        QTRY_COMPARE(folder->rowCount(), 3);
        QCOMPARE(root->property("cursor").toInt(), 2);
        QCOMPARE(folder->get(2).value("name").toString(), QString("beside.txt"));
        QCOMPARE(folder->selectedCount(), 2);

        // The range's start keeps to its own item too, though the folder
        // opened between it and the cursor: a Shift-click then selects from
        // it, not from where its row was.
        folder->setExpanded(0, false);
        QCOMPARE(folder->rowCount(), 2);
        QDir(home.path()).mkpath("files/bar");
        write(home.filePath("files/bar/in-bar.txt"), "x");
        QTRY_COMPARE(folder->rowCount(), 3);
        QTRY_VERIFY([&] {
            QVariant path;
            QMetaObject::invokeMethod(root.get(), "rowPath", Q_RETURN_ARG(QVariant, path), Q_ARG(QVariant, 2));
            return path.toString() == home.filePath("files/beside.txt");
        }());
        // alpha, bar, beside.txt: start on alpha, Shift-click beside.txt.
        QMetaObject::invokeMethod(root.get(), "clickRow", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
        QMetaObject::invokeMethod(root.get(), "clickRow", Q_ARG(QVariant, 2), Q_ARG(QVariant, int(Qt::ShiftModifier)));
        QCOMPARE(folder->selectedCount(), 3);
        folder->setExpanded(1, true);
        QTRY_COMPARE(folder->rowCount(), 4);
        QTRY_VERIFY([&] {
            QVariant path;
            QMetaObject::invokeMethod(root.get(), "rowPath", Q_RETURN_ARG(QVariant, path), Q_ARG(QVariant, 2));
            return path.toString() == home.filePath("files/bar/in-bar.txt");
        }());
        // alpha, bar, in-bar.txt, beside.txt: Shift-click in-bar.txt
        // selects alpha through it.
        QMetaObject::invokeMethod(root.get(), "clickRow", Q_ARG(QVariant, 2), Q_ARG(QVariant, int(Qt::ShiftModifier)));
        QCOMPARE(folder->selectedCount(), 3);
        QVERIFY(folder->isSelected(0));
        QVERIFY(!folder->isSelected(3));

        // With nothing selected and no cursor (a click on empty space), the
        // first Shift-click starts the range and the second extends it.
        folder->clearSelection();
        QMetaObject::invokeMethod(root.get(), "letGo");
        QCOMPARE(folder->selectedCount(), 0);
        QMetaObject::invokeMethod(root.get(), "clickRow", Q_ARG(QVariant, 1), Q_ARG(QVariant, int(Qt::ShiftModifier)));
        QCOMPARE(folder->selectedCount(), 1);
        QMetaObject::invokeMethod(root.get(), "clickRow", Q_ARG(QVariant, 3), Q_ARG(QVariant, int(Qt::ShiftModifier)));
        QCOMPARE(folder->selectedCount(), 3);
        QVERIFY(!folder->isSelected(0));
    }

    // Renamed inside a folder opened in the list's tree, an item stays
    // selected under its new name, wherever that sorts it.
    // Ctrl+= and Ctrl+-, Ctrl+scroll and Ctrl+0 size the list's rows as
    // they do the grid's tiles: one size step for the pane, both views.
    void listRowsFollowTheSizeStep()
    {
        QTemporaryDir home, plugins;
        QDir(home.path()).mkpath("files");
        for (const char *name : {"a.txt", "b.txt", "c.txt"})
            write(home.filePath(QString("files/") + name), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "list"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                // Collects garbage while the pane's view is still loading.
                Loader { sourceComponent: Item { Component.onCompleted: gc() } }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ListSizeTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->count(), 3);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));
        QTest::keyClick(window, Qt::Key_Down);
        QQuickItem *list = nullptr;
        for (auto *item : root->findChildren<QQuickItem *>())
            if (item->metaObject()->indexOfProperty("rowHeight") >= 0
                && item->metaObject()->indexOfProperty("currentItem") >= 0)
                list = item;
        QVERIFY(list);
        const auto rowHeight = [&] {
            auto *row = list->property("currentItem").value<QQuickItem *>();
            return row ? row->height() : 0.0;
        };
        QTRY_COMPARE(rowHeight(), 32.0);

        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QTRY_COMPARE(rowHeight(), 40.0);
        const QPointF middle(list->width() / 2, list->height() / 2);
        QWheelEvent up(list->mapToScene(middle), list->mapToScene(middle), QPoint(), QPoint(0, 240), Qt::NoButton,
                       Qt::ControlModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &up);
        QTRY_COMPARE(rowHeight(), 64.0);
        QCOMPARE(root->property("zoom").toReal(), 2.0);
        // The biggest step is the last.
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(root->property("zoom").toReal(), 2.0);
        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QTRY_COMPARE(rowHeight(), 32.0);
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_COMPARE(rowHeight(), 24.0);
    }

    // The columns follow the same size step as the list: their rows grow
    // with Ctrl+=, Ctrl+scroll and shrink with Ctrl+- / Ctrl+0, without
    // scrolling a scrollable column when Ctrl+wheel is used.
    void columnRowsFollowTheSizeStep()
    {
        QTemporaryDir home, plugins;
        QDir(home.path()).mkpath("files/00-sub");
        write(home.filePath("files/00-sub/leaf.txt"), "x");
        for (int i = 0; i < 60; ++i)
            write(home.filePath(QString("files/f%1.txt").arg(i, 2, 10, QChar('0'))), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "columns"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnSizeTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        const QString filesPath = home.filePath("files");
        const QString subPath = home.filePath("files/00-sub");
        backend.navigate(filesPath);
        QTRY_COMPARE(backend.folder()->count(), 61);
        QCOMPARE(backend.folder()->indexOfPath(subPath), 0);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));
        QQuickItem *columns = nullptr;
        for (auto *item : root->findChildren<QQuickItem *>())
            if (item->metaObject()->indexOfProperty("rowHeight") >= 0
                && item->metaObject()->indexOfProperty("columnStep") >= 0)
                columns = item;
        QVERIFY(columns);

        // Select the subfolder (row 0) so ancestor, here, and inside columns are all visible.
        QQuickItem *here = nullptr;
        for (auto *item : columns->findChildren<QQuickItem *>()) {
            if (item->inherits("QQuickListView") && item->property("model").value<QObject *>() == backend.folder()) {
                here = item;
                break;
            }
        }
        QVERIFY(here);
        QTest::keyClick(window, Qt::Key_Home);
        QTRY_COMPARE(here->property("currentIndex").toInt(), 0);

        const std::function<QQuickItem *(QQuickItem *, const QString &)> findColumnByPath =
            [&](QQuickItem *parent, const QString &path) -> QQuickItem * {
            for (auto *item : parent->childItems()) {
                if (item->inherits("QQuickListView") && item->isVisible()) {
                    if (const auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>()))
                        if (model->path() == path)
                            return item;
                }
                if (auto *found = findColumnByPath(item, path))
                    return found;
            }
            return nullptr;
        };
        QQuickItem *ancestor = nullptr;
        QQuickItem *inside = nullptr;
        QTRY_VERIFY((ancestor = findColumnByPath(columns, home.path())) != nullptr);
        QTRY_VERIFY((inside = findColumnByPath(columns, subPath)) != nullptr);

        // A drawn row inside a specific column.
        const std::function<qreal(QQuickItem *)> rowIn = [&](QQuickItem *parent) -> qreal {
            for (auto *item : parent->childItems()) {
                if (item->metaObject()->indexOfProperty("picture") >= 0 && item->isVisible())
                    return item->height();
                if (const qreal found = rowIn(item))
                    return found;
            }
            return 0.0;
        };
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 32.0);
        QTRY_COMPARE(rowIn(ancestor), 32.0);
        QTRY_COMPARE(rowIn(here), 32.0);
        QTRY_COMPARE(rowIn(inside), 32.0);

        // Ctrl+= grows rows across all three columns (ancestor, here, inside).
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 40.0);
        QTRY_COMPARE(rowIn(ancestor), 40.0);
        QTRY_COMPARE(rowIn(here), 40.0);
        QTRY_COMPARE(rowIn(inside), 40.0);

        // Ctrl+0 resets to 1.0x, Ctrl+- shrinks to 0.75x (24 px).
        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 32.0);
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_COMPARE(root->property("zoom").toReal(), 0.75);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 24.0);
        QTRY_COMPARE(rowIn(ancestor), 24.0);
        QTRY_COMPARE(rowIn(here), 24.0);
        QTRY_COMPARE(rowIn(inside), 24.0);
        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 32.0);

        // Ctrl+scroll DOWN and UP over a scrollable column (contentY > 0) steps zoom
        // without scrolling the column's contentY.
        here->setProperty("currentIndex", 8);
        here->setProperty("contentY", 160.0);
        QTRY_COMPARE(here->property("contentY").toReal(), 160.0);
        const QPointF hereCenter = here->mapToScene(QPointF(here->width() / 2, here->height() / 2));

        QWheelEvent ctrlDown(hereCenter, window->mapToGlobal(hereCenter), QPoint(), QPoint(0, -120),
                             Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &ctrlDown);
        QTRY_COMPARE(root->property("zoom").toReal(), 0.75);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 24.0);
        QTest::qWait(50);
        QCOMPARE(here->property("contentY").toReal(), 160.0);

        QWheelEvent ctrlUp(hereCenter, window->mapToGlobal(hereCenter), QPoint(), QPoint(0, 240),
                           Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &ctrlUp);
        QTRY_COMPARE(root->property("zoom").toReal(), 1.25);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 40.0);
        QTest::qWait(50);
        QCOMPARE(here->property("contentY").toReal(), 160.0);

        // Plain scroll (no Ctrl) still passes through to the column underneath.
        QWheelEvent plainDown(hereCenter, window->mapToGlobal(hereCenter), QPoint(), QPoint(0, -120),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &plainDown);
        QTRY_VERIFY(here->property("contentY").toReal() > 160.0);
        QCOMPARE(root->property("zoom").toReal(), 1.25);

        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 32.0);

        // Zooming in keeps the selected row on screen, even from the end of a long column.
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(here->property("currentIndex").toInt(), 60);
        const auto selectedRowShown = [&] {
            auto *row = here->property("currentItem").value<QQuickItem *>();
            if (!row)
                return false;
            const QRectF rect = row->mapRectToItem(here, QRectF(0, 0, row->width(), row->height()));
            return rect.top() >= 0 && rect.bottom() <= here->height();
        };
        QTRY_VERIFY(selectedRowShown());
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QTRY_COMPARE(columns->property("rowHeight").toReal(), 48.0);
        QTRY_VERIFY(selectedRowShown());
    }

    // Narrow file chooser column clamping respects the zoomed row width at
    // 2.0x textScale + 2.0x zoom so rows are never crushed narrower than a zoomed FileRow.
    void narrowChooserColumnsRespectZoom()
    {
        QTemporaryDir home, cfgDir;
        QDir(home.path()).mkpath("files/sub");
        write(home.filePath("files/sub/leaf.txt"), "x");
        const auto configEnv = envGuard("XDG_CONFIG_HOME", cfgDir.path());
        QDir(cfgDir.path()).mkpath("omarchy");
        write(cfgDir.filePath("omarchy/shell.toml"), "[font]\nbase-size = 24\n");

        Backend backend(home.path());
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->count(), 1);
        Theme theme(home.filePath("theme"));
        theme.followSystemFont();
        QCOMPARE(theme.textScale(), 2.0);
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", true);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", home.path()}});
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 520; height: 500; visible: true
                FolderColumns { id: columns; anchors.fill: parent }
                readonly property var columnsItem: columns
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ChooserZoomClampTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *columns = root->property("columnsItem").value<QQuickItem *>();
        QVERIFY(columns);

        // At 2.0x textScale, preferred = 520 and half = floor((520 - 1) / 2) = 259.
        // At 1.0x zoom: minReadable = 172 + 40 + 28 = 240 <= 259, so two columns fit (259 px each).
        QTRY_COMPARE(columns->property("columnWidth").toInt(), 259);

        // At 2.0x zoom: minReadable = 172 + 80 + 28 = 280 > 259, so clamping must NOT crush
        // columns to 259 px; it falls back to fitting one readable column (520 px).
        columns->setProperty("zoom", 2.0);
        QTRY_COMPARE(columns->property("columnWidth").toInt(), 520);
        QVERIFY(columns->property("columnWidth").toInt() >= 280);

        // Widening to 580 px (half = 289 >= 280) allows two readable zoomed columns again.
        window->resize(580, 500);
        QTRY_COMPARE(columns->property("columnWidth").toInt(), 289);

        // Narrower than one readable zoomed column (250 px < 280 px): hold the
        // readable floor (280 px) instead of jumping to the 520 px preferred width.
        window->resize(250, 500);
        QTRY_COMPARE(columns->property("columnWidth").toInt(), 280);
    }

    void listKeepsARenamedNestedItemSelected()
    {
        QTemporaryDir home, plugins;
        QDir(home.path()).mkpath("files/alpha");
        for (const char *name : {"a.txt", "b.txt", "c.txt"})
            write(home.filePath(QString("files/alpha/") + name), "x");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "list"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/RenameNestedTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *pane = root->property("paneItem").value<QObject *>();
        QVERIFY(pane);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));
        FolderModel *folder = backend.folder();
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(folder->count(), 1);
        folder->setExpanded(0, true);
        QTRY_COMPARE(folder->count(), 4);
        const auto cursor = [&] { return pane->property("current").toMap().value("path").toString(); };
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(cursor(), home.filePath("files/alpha/a.txt"));

        // a.txt renamed to z.txt sorts last: the cursor goes with it.
        QCOMPARE(fileOps.rename(home.filePath("files/alpha/a.txt"), "z.txt"), QString());
        QTRY_COMPARE_WITH_TIMEOUT(cursor(), home.filePath("files/alpha/z.txt"), 3000);
        QCOMPARE(folder->get(folder->indexOfPath(home.filePath("files/alpha/z.txt"))).value("selected").toBool(), true);
        QCOMPARE(folder->selectedCount(), 1);

        // The preview stepping to a file in the opened folder moves the
        // cursor to its row, so ↑ and ↓ step from there; one outside the
        // folder shown leaves it be.
        backend.previewSaid(home.filePath("files/alpha/b.txt"));
        QTRY_COMPARE(cursor(), home.filePath("files/alpha/b.txt"));
        backend.previewSaid(home.filePath("elsewhere/x.txt"));
        QCOMPARE(cursor(), home.filePath("files/alpha/b.txt"));
    }

    // Right-click selects the item under the pointer in a scrolled view too,
    // not one as far further on as the view is scrolled (#129): the menu
    // acted on another file.
    void rightClickPicksTheItemUnderItWhenScrolled_data()
    {
        QTest::addColumn<QString>("viewType");
        QTest::newRow("grid") << QString("FolderGrid");
        QTest::newRow("list") << QString("FolderList");
        QTest::newRow("columns") << QString("FolderColumns");
    }

    void rightClickPicksTheItemUnderItWhenScrolled()
    {
        QFETCH(QString, viewType);
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkdir("files"));
        for (int i = 0; i < 80; ++i)
            write(home.filePath(QString("files/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->rowCount(), 80);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 600; height: 400; visible: true
                property alias cursor: folderView.currentIndex
                property string menuFor: ""
                %1 { id: folderView; anchors.fill: parent; Component.onCompleted: focusView()
                     onContextMenu: (item, folder, at) => menuFor = item ? item.name : "" }
                // The item drawn at a point of the window.
                function nameAt(x, y) {
                    const views = []
                    const walk = (item) => {
                        if (item.model === backend.folder && item.indexAt !== undefined) views.push(item)
                        for (const child of item.children) walk(child)
                    }
                    walk(folderView)
                    const view = views[0]
                    const p = view.mapFromItem(null, x, y)
                    const index = view.indexAt(p.x + view.contentX, p.y + view.contentY)
                    return index >= 0 ? backend.folder.get(index).name : ""
                }
            }
        )").arg(viewType).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/RightClickTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        // Scrolled well down, by putting the cursor far on.
        root->setProperty("cursor", 60);
        // In the columns, in the column of the folder shown, after its parent's.
        const QPoint at(viewType == "FolderColumns" ? 390 : 200, window->height() / 2);
        QVariant expected;
        // Once the view has scrolled to the cursor and drawn what's there.
        QTRY_VERIFY((QMetaObject::invokeMethod(root.get(), "nameAt", Q_RETURN_ARG(QVariant, expected), Q_ARG(QVariant, at.x()), Q_ARG(QVariant, at.y())),
                     !expected.toString().isEmpty()));
        QTest::mouseClick(window, Qt::RightButton, {}, at);
        QTRY_COMPARE(root->property("menuFor").toString(), expected.toString());
    }

    // The columns' own right-click handlers, for a folder on the way here
    // and for what's inside the selected folder, pick what's under the
    // pointer in a scrolled column too, and say the folder it's in.
    void columnsRightClickPicksTheItemUnderItWhenScrolled()
    {
        QTemporaryDir home;
        for (int i = 0; i < 60; ++i)
            QDir(home.path()).mkpath(QString("many/d%1").arg(i, 2, 10, QLatin1Char('0')));
        QDir(home.path()).mkpath("many/d50/inner");
        for (int i = 0; i < 60; ++i)
            write(home.filePath(QString("many/d50/inner/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("many/d50"));
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 1000; height: 400; visible: true
                property alias cursor: folderView.currentIndex
                property string menuFor: ""
                FolderColumns { id: folderView; anchors.fill: parent; Component.onCompleted: focusView()
                     onContextMenu: (item, folder, at) => menuFor = (item ? item.name : "") + " in " + folder }
                // The columns, by the folder each shows.
                function views() {
                    const found = []
                    const walk = (item) => {
                        if (item.indexAt !== undefined && item.model && item.model.path !== undefined) found.push(item)
                        for (const child of item.children) walk(child)
                    }
                    walk(folderView)
                    return found
                }
                // Whether the columns of these folders have read their rows.
                function loaded(suffixes) {
                    return suffixes.every(suffix => views().some(view =>
                        view.model.path.endsWith(suffix) && !view.model.loading && view.count > 0))
                }
                function scroll(suffix, y) {
                    for (const view of views())
                        if (view.model.path.endsWith(suffix)) view.contentY = y
                }
                // What's drawn at a point of the window, and in which folder.
                function nameAt(x, y) {
                    for (const view of views()) {
                        const p = view.mapFromItem(null, x, y)
                        if (p.x < 0 || p.y < 0 || p.x >= view.width || p.y >= view.height || !view.visible)
                            continue
                        const index = view.indexAt(p.x + view.contentX, p.y + view.contentY)
                        return index >= 0 ? view.model.get(index).name + " in " + view.model.path : ""
                    }
                    return ""
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsRightClickTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        // Inner selected: many's column, scrolled to d50, then d50's, then
        // inner's, scrolled down too.
        root->setProperty("cursor", 0);
        // Each column reads its folder on its own: both are waited for.
        const auto loaded = [&] {
            QVariant done;
            QMetaObject::invokeMethod(root.get(), "loaded", Q_RETURN_ARG(QVariant, done),
                                      Q_ARG(QVariant, QStringList({"/many", "/inner"})));
            return done.toBool();
        };
        QTRY_VERIFY(loaded());
        QMetaObject::invokeMethod(root.get(), "scroll", Q_ARG(QVariant, "/inner"), Q_ARG(QVariant, 600));
        const auto nameAt = [&](const QPoint &at) {
            QVariant name;
            QMetaObject::invokeMethod(root.get(), "nameAt", Q_RETURN_ARG(QVariant, name), Q_ARG(QVariant, at.x()), Q_ARG(QVariant, at.y()));
            return name.toString();
        };
        // A folder on the way here (many, column 2 after home's) and what's
        // inside the selected folder (the last column).
        for (const QPoint at : {QPoint(390, 200), QPoint(910, 200)}) {
            QTRY_VERIFY(!nameAt(at).isEmpty());
            const QString expected = nameAt(at);
            root->setProperty("menuFor", QString());
            QTest::mouseClick(window, Qt::RightButton, {}, at);
            QTRY_COMPARE(root->property("menuFor").toString(), expected);
        }
    }

    void gridBandHitsTheTilesBothWays()
    {
        // The rubber band's hit areas sit where the grid put the tiles, also
        // mirrored with a width the columns don't divide evenly.
        QTemporaryDir home;
        for (const char *name : {"a", "b", "c", "d", "e", "f", "g"})
            write(home.filePath(name), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 7);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Window {\n"
                          "    property bool mirrored\n"
                          "    width: 1003; height: 600; visible: true\n"
                          "    Item { anchors.fill: parent\n"
                          "        LayoutMirroring.enabled: mirrored; LayoutMirroring.childrenInherit: true\n"
                          "        FolderGrid { id: grid; anchors.fill: parent } }\n"
                          "    function misplaced() {\n"
                          "        grid.forceLayout()\n"
                          "        const band = Array.from(grid.children).concat(Array.from(grid.contentItem.children))\n"
                          "                          .find(child => child.rectOf !== undefined)\n"
                          "        const off = []\n"
                          "        for (let i = 0; i < grid.count; ++i) {\n"
                          "            if (!grid.itemAtIndex(i)) return 'no tile ' + i\n"
                          "            const at = grid.itemAtIndex(i).mapToItem(band, 14, 12)\n"
                          "            if (band.rectOf(i).x !== at.x || band.rectOf(i).y !== at.y)\n"
                          "                off.push(i + ': ' + band.rectOf(i).x + ',' + band.rectOf(i).y + ' not ' + at.x + ',' + at.y)\n"
                          "        }\n"
                          "        return grid.count + (off.length ? ' ' + off.join('; ') : '')\n"
                          "    }\n"
                          "}\n",
                          QUrl::fromLocalFile(sourceFolder() + "/GridBandTest.qml"));
        for (const bool mirrored : {false, true}) {
            std::unique_ptr<QObject> window(component.createWithInitialProperties({{"mirrored", mirrored}}));
            QVERIFY2(window, qPrintable(component.errorString()));
            auto misplaced = [&] {
                QVariant result;
                QMetaObject::invokeMethod(window.get(), "misplaced", Q_RETURN_ARG(QVariant, result));
                return result.toString();
            };
            QTRY_COMPARE(misplaced(), QString("7"));
        }
    }

    void gridBandStartsBetweenTiles()
    {
        // A band can start in the padding between two tiles, not only past
        // the last one: in a full folder that's all the empty space there is.
        QTemporaryDir home;
        for (const char *name : {"a", "b", "c", "d", "e", "f", "g"})
            write(home.filePath(name), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 7);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        // Five columns of 200 by 192, each tile drawn at 14..186 across.
        component.setData("import QtQuick\n"
                          "Window { width: 1000; height: 600; visible: true\n"
                          "    FolderGrid { anchors.fill: parent } }\n",
                          QUrl::fromLocalFile(sourceFolder() + "/GridBandStartTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        // From between a and b, over b, c and g below b.
        QTest::mousePress(window, Qt::LeftButton, {}, QPoint(200, 100));
        for (int step = 1; step <= 10; ++step)
            QTest::mouseMove(window, QPoint(200 + step * 30, 100 + step * 15));
        QTest::mouseRelease(window, Qt::LeftButton, {}, QPoint(500, 250));
        QStringList names;
        for (const QString &path : backend.folder()->selectedPaths())
            names << QFileInfo(path).fileName();
        names.sort();
        QCOMPARE(names, QStringList({"b", "c", "g"}));

        // A click on a tile's picture still picks that tile.
        QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(100, 60));
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a")}));

        // Ctrl+click adds another one, and rapidly Ctrl+clicking the exact same
        // spot again removes it without triggering double-click activation.
        QVERIFY(QDir(home.path()).mkdir("zdir"));
        QTRY_COMPARE(backend.folder()->rowCount(), 8);
        QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(100, 60));
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a")}));
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, QPoint(500, 260), 1);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a"), home.filePath("zdir")}));
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, QPoint(500, 260), 1);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a")}));
        QCOMPARE(backend.path(), home.path());

        // Ctrl+clicking empty space between tiles preserves the selection.
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, QPoint(200, 100));
        QCOMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a")}));

        // Ctrl+Shift+click adds a disjoint range without dropping the first selection.
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, QPoint(500, 60));
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, QPoint(900, 60));
        QTRY_COMPARE(backend.folder()->selectedPaths(),
                     QStringList({home.filePath("a"), home.filePath("c"), home.filePath("d"), home.filePath("e")}));

        // A band started with Ctrl held adds to what's selected.
        QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(100, 60));
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a")}));
        QTest::mousePress(window, Qt::LeftButton, Qt::ControlModifier, QPoint(200, 100));
        for (int step = 1; step <= 10; ++step)
            QTest::mouseEvent(QTest::MouseMove, window, Qt::NoButton, Qt::ControlModifier,
                              QPoint(200 + step * 30, 100 + step * 15));
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ControlModifier, QPoint(500, 250));
        QTRY_COMPARE(backend.folder()->selectedPaths(),
                     QStringList({home.filePath("a"), home.filePath("b"), home.filePath("c"),
                                  home.filePath("g"), home.filePath("zdir")}));
    }

    void folderViewsKeepNoCacheBuffer_data()
    {
        QTest::addColumn<QString>("pane");
        QTest::newRow("grid") << QString("FolderGrid");
        QTest::newRow("list") << QString("FolderList");
        QTest::newRow("columns") << QString("FolderColumns");
    }

    void folderViewsKeepNoCacheBuffer()
    {
        // An idle window draws no frames offscreen, so this checks the cause
        // instead: Qt's pause before filling a cache buffer can leave it drawing.
        QFETCH(QString, pane);
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("a/b"));
        Backend backend(home.path());
        backend.navigate(home.filePath("a"));
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            Window {
                width: 800; height: 300; visible: true
                %1 { id: pane; anchors.fill: parent }
                function buffersIn(item) {
                    const own = item instanceof ListView || item instanceof GridView ? [item.cacheBuffer] : []
                    return own.concat(...Array.from(item.children, child => buffersIn(child)))
                }
                function buffers() { return buffersIn(pane) }
            }
        )").arg(pane).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/CacheBufferTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        const auto buffers = [&] {
            QVariant found;
            QMetaObject::invokeMethod(root.get(), "buffers", Q_RETURN_ARG(QVariant, found));
            return found.toList();
        };
        QTRY_COMPARE(buffers().size(), pane == "FolderColumns" ? 3 : 1);
        QCOMPARE(buffers(), QVariantList(buffers().size(), 0));
    }

    void cutItemsFadeTheirPictures()
    {
        // A cut folder's card and a cut file's picture fade, in the grid and the list, until pasted.
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("nightly"));
        const QString folder = home.filePath("nightly");
        Theme theme(home.filePath("theme"));
        Backend backend(home.path());
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        const QVariantMap item{{"index", 0}, {"name", "nightly"}, {"path", folder}, {"isDir", true}, {"kind", "folder"},
                               {"mime", "inode/directory"}, {"extension", QString()}, {"itemCount", 0}, {"icon", QString()},
                               {"size", 0}, {"modified", QDateTime::currentDateTime()}, {"selected", false},
                               {"depth", 0}, {"expanded", false}};
        for (const QString &view : {QString("FileTile"), QString("FileRow")}) {
            QQmlComponent component(&engine);
            component.setData(("import QtQuick\n" + view + " { width: 168; height: 192 }\n").toUtf8(),
                              QUrl::fromLocalFile(sourceFolder() + "/CutFadeTest.qml"));
            QVariantMap properties = item;
            if (view == "FileTile")
                properties.remove("depth"), properties.remove("expanded");
            std::unique_ptr<QObject> shown(component.createWithInitialProperties(properties));
            QVERIFY2(shown, qPrintable(component.errorString()));
            QObject *picture = shown->findChild<QObject *>("picture");
            QVERIFY(picture);
            QCOMPARE(picture->property("opacity").toReal(), 1.0);
            fileOps.cut({folder});
            QTRY_COMPARE(picture->property("opacity").toReal(), 0.4);
            fileOps.copy({folder});
            QTRY_COMPARE(picture->property("opacity").toReal(), 1.0);
        }
    }

    void renameDialogShieldsTilesUnderneathFromMouseDrag()
    {
        QTemporaryDir dir;
        for (int i = 0; i < 12; ++i)
            write(dir.filePath(QString("file_%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("grid"), QSize(900, 640), 12);
        QVERIFY(f.ready);
        Backend *backend = f.backend;
        QQuickWindow *window = f.window;
        QQuickItem *pane = f.pane;
        QCoreApplication::processEvents();
        QMetaObject::invokeMethod(pane, "openRename", Q_ARG(QVariant, backend->folder()->get(0)));
        QTRY_VERIFY(pane->property("asking").toBool());
        // The folder view behind the dialog must be disabled so tiles' TapHandler
        // and DragHandler cannot steal clicks or text-highlight drags (#130).
        QQuickItem *field = window->activeFocusItem();
        QVERIFY(field);
        QCOMPARE(field->property("text").toString(), QString("file_00.txt"));
        QQuickItem *gridView = nullptr;
        for (QQuickItem *item : pane->findChildren<QQuickItem *>()) {
            if (item->inherits("QQuickGridView")) {
                gridView = item;
                break;
            }
        }
        QVERIFY(gridView);
        QVERIFY(!gridView->isEnabled());

        // Drag across the text field; it must select text rather than picking a tile underneath.
        const QPoint from = field->mapToScene(QPointF(10, field->height() / 2)).toPoint();
        const QPoint to = field->mapToScene(QPointF(80, field->height() / 2)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
        QTest::mouseMove(window, to);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
        QCoreApplication::processEvents();
        QCOMPARE(backend->folder()->selectedPaths(), QStringList{dir.filePath("file_00.txt")});

        // Closing the dialog re-enables the view and returns keyboard focus to it.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(gridView->isEnabled());
        QTRY_VERIFY(gridView->hasActiveFocus());
        closeAndFlush(window);
    }

    void kineticScrollCoastsOnTouchpadEndAndAnimatesMouseWheel()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                width: 300; height: 200; visible: true
                Flickable {
                    id: flick
                    objectName: "flick"
                    property int ctrlWheels: 0
                    anchors.fill: parent
                    contentWidth: width
                    contentHeight: 2000
                    boundsBehavior: Flickable.StopAtBounds
                    flickDeceleration: 1800
                    maximumFlickVelocity: 5000
                    KineticScroll { target: flick }
                    WheelHandler {
                        acceptedModifiers: Qt.ControlModifier
                        onWheel: flick.ctrlWheels += 1
                    }
                }
            }
        )", QUrl("file:///KineticScrollTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *flick = window->findChild<QQuickItem *>("flick");
        QVERIFY(flick);

        const QPointF center(150, 100);
        const QPointingDevice *pad = QPointingDevice::primaryPointingDevice();
        const auto sendWheel = [&](QPoint pixelDelta, QPoint angleDelta, Qt::ScrollPhase phase,
                                   Qt::KeyboardModifiers mods, quint64 ts) {
            QWheelEvent ev(center, window->mapToGlobal(center), pixelDelta, angleDelta,
                           Qt::NoButton, mods, phase, false, Qt::MouseEventNotSynthesized, pad);
            ev.setTimestamp(ts);
            QCoreApplication::sendEvent(window, &ev);
        };

        // 1) Touchpad swipe followed by ScrollEnd triggers kinetic coasting (#170).
        flick->setProperty("contentY", 500);
        sendWheel(QPoint(0, -30), QPoint(0, -30), Qt::ScrollBegin, Qt::NoModifier, 100);
        sendWheel(QPoint(0, -30), QPoint(0, -30), Qt::ScrollUpdate, Qt::NoModifier, 116);
        sendWheel(QPoint(0, -30), QPoint(0, -30), Qt::ScrollUpdate, Qt::NoModifier, 132);
        const qreal beforeLift = flick->property("contentY").toReal();
        sendWheel(QPoint(0, 0), QPoint(0, 0), Qt::ScrollEnd, Qt::NoModifier, 140);
        QTRY_VERIFY(flick->property("contentY").toReal() > beforeLift + 80);

        // 2) ScrollMomentum clears the velocity buffer so OS momentum never double-coasts.
        QMetaObject::invokeMethod(flick, "cancelFlick");
        flick->setProperty("contentY", 500);
        sendWheel(QPoint(0, -25), QPoint(0, -25), Qt::ScrollBegin, Qt::NoModifier, 300);
        sendWheel(QPoint(0, -25), QPoint(0, -25), Qt::ScrollUpdate, Qt::NoModifier, 316);
        sendWheel(QPoint(0, -10), QPoint(0, -10), Qt::ScrollMomentum, Qt::NoModifier, 332);
        sendWheel(QPoint(0, 0), QPoint(0, 0), Qt::ScrollEnd, Qt::NoModifier, 348);
        QVERIFY(!flick->property("flicking").toBool());

        // 3) Discrete mouse wheel scrolls smoothly via animation and leaves Ctrl+wheel to WheelHandler.
        flick->setProperty("contentY", 0);
        sendWheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase, Qt::ControlModifier, 500);
        QTRY_COMPARE(flick->property("ctrlWheels").toInt(), 1);
        // Negative invariant: wait past kWheelDurationMs (110 ms) to confirm Ctrl+wheel starts no scroll animation.
        QTest::qWait(150);
        QCOMPARE(flick->property("contentY").toReal(), 0.0);

        sendWheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase, Qt::NoModifier, 600);
        QTRY_VERIFY(flick->property("contentY").toReal() >= 90.0);

        // 4) Reversing wheel direction mid-animation scrolls immediately in the new direction.
        flick->setProperty("contentY", 500);
        sendWheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase, Qt::NoModifier, 700);
        sendWheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase, Qt::NoModifier, 705);
        sendWheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase, Qt::NoModifier, 710);
        const qreal beforeReverse = flick->property("contentY").toReal();
        sendWheel(QPoint(), QPoint(0, 120), Qt::NoScrollPhase, Qt::NoModifier, 715);
        QTRY_VERIFY(flick->property("contentY").toReal() < beforeReverse - 80.0);

        // 5) Shrinking contentHeight mid-animation clamps to the new bottom instead of overshooting.
        flick->setProperty("contentY", 1500);
        sendWheel(QPoint(), QPoint(0, -240), Qt::NoScrollPhase, Qt::NoModifier, 800);
        flick->setProperty("contentHeight", 1700);
        // Negative invariant: wait past kWheelDurationMs (110 ms) to confirm animation never overshoots clamped bottom.
        QTest::qWait(150);
        QVERIFY(flick->property("contentY").toReal() <= 1500.0 + 0.5);
    }

    void columnsBandSelectsFromEmptySpaceWithoutNegativeScroll()
    {
        QTemporaryDir dir;
        write(dir.filePath("a.txt"), "x");
        write(dir.filePath("b.txt"), "x");
        write(dir.filePath("c.txt"), "x");
        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("columns"), QSize(900, 500), 3);
        QVERIFY(f.ready);
        Backend *backend = f.backend;
        QQuickWindow *window = f.window;
        QQuickItem *pane = f.pane;
        QCoreApplication::processEvents();
        // Find the active column ListView (model == backend->folder()).
        QQuickItem *here = nullptr;
        for (QQuickItem *item : pane->findChildren<QQuickItem *>()) {
            if (item->inherits("QQuickListView")
                && item->property("model").value<QObject *>() == backend->folder()) {
                here = item;
                break;
            }
        }
        QVERIFY(here);
        // Drag upward from empty space near the bottom of a short folder (#126):
        // must select items and never push contentY negative.
        const QPoint bottom = here->mapToScene(QPointF(here->width() / 2, here->height() - 10)).toPoint();
        const QPoint up = here->mapToScene(QPointF(here->width() / 2, 16)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, bottom);
        QTest::mouseMove(window, bottom - QPoint(0, 10));
        QTest::mouseMove(window, up);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
        QCoreApplication::processEvents();
        QCOMPARE(backend->folder()->selectedCount(), 3);
        QVERIFY(here->property("contentY").toReal() >= 0.0);

        // Plain click in empty space clears selection without error.
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, bottom);
        QCoreApplication::processEvents();
        QCOMPARE(backend->folder()->selectedCount(), 0);
        closeAndFlush(window);
    }

    void ctrlLReselectsOpenPathBarAndRespectsModals()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("alpha");
        QDir(dir.path()).mkdir("beta");
        write(dir.filePath("note.txt"), "x");
        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("columns"), QSize(900, 600), 3);
        QVERIFY(f.ready);
        Backend *backend = f.backend;
        QQuickWindow *window = f.window;
        QQuickItem *pane = f.pane;
        QCoreApplication::processEvents();
        const auto type = [&](const QString &text) {
            for (const char ch : text.toUtf8())
                QTest::keyClick(window, ch);
        };
        const auto pathField = [&]() -> QQuickItem * {
            QQuickItem *focused = window->activeFocusItem();
            if (focused && focused->property("placeholderText").toString().startsWith("A folder"))
                return focused;
            return nullptr;
        };

        // After entering an invalid path, the path bar stays open with no
        // selection; pressing Ctrl+L selects all text so typing replaces it.
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(pane->property("editingPath").toBool() && pathField());
        QCOMPARE(pathField()->property("selectedText").toString(), pathField()->property("text").toString());

        const QString bogus = dir.filePath("does-not-exist");
        type(bogus);
        QCOMPARE(pathField()->property("text").toString(), bogus);
        QTest::keyClick(window, Qt::Key_Return);
        QCoreApplication::processEvents();
        QVERIFY(pane->property("editingPath").toBool());
        QCOMPARE(pathField()->property("selectedText").toString(), QString());

        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(pane->property("editingPath").toBool());
        QCOMPARE(pathField()->property("selectedText").toString(), bogus);

        const QString beta = dir.filePath("beta");
        type(beta);
        QCOMPARE(pathField()->property("text").toString(), beta);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend->path(), beta);
        QTRY_VERIFY(!pane->property("editingPath").toBool());

        // 2) After Tab-completing in the open path bar, Alt+D / Ctrl+L selects
        // all text so typing a replacement path replaces instead of appending.
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(pane->property("editingPath").toBool() && pathField());
        type(dir.filePath("al"));
        QTest::keyClick(window, Qt::Key_Tab);
        QCoreApplication::processEvents();
        QCOMPARE(pathField()->property("text").toString(), dir.filePath("alpha") + "/");
        QCOMPARE(pathField()->property("selectedText").toString(), QString());

        QTest::keyClick(window, Qt::Key_D, Qt::AltModifier);
        QCoreApplication::processEvents();
        QCOMPARE(pathField()->property("selectedText").toString(), dir.filePath("alpha") + "/");
        type(dir.path());
        QCOMPARE(pathField()->property("text").toString(), dir.path());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend->path(), dir.path());
        QTRY_VERIFY(!pane->property("editingPath").toBool());

        // 3) Ctrl+L switches cleanly from search to the path bar and cancels
        // any pending debounced search so it cannot fire in the next folder.
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(window->activeFocusItem() && !pane->property("editingPath").toBool());
        type("alpha");
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(pane->property("editingPath").toBool() && pathField());
        QCOMPARE(pathField()->property("selectedText").toString(), pathField()->property("text").toString());
        type(beta);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend->path(), beta);
        QTRY_VERIFY(!pane->property("editingPath").toBool());
        // Negative invariant: wait past PathBar's 150 ms searchDelay to confirm cancelled search never fires.
        QTest::qWait(220);
        QCOMPARE(backend->folder()->query(), QString());
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(window->activeFocusItem());
        QCOMPARE(window->activeFocusItem()->property("text").toString(), QString());
        QTest::keyClick(window, Qt::Key_Escape);
        QCoreApplication::processEvents();

        // 4) Ctrl+L does not fire while a modal dialog (asking) is open.
        backend->navigate(dir.path());
        QTRY_COMPARE(backend->folder()->count(), 3);
        QMetaObject::invokeMethod(pane, "openRename", Q_ARG(QVariant, backend->folder()->get(0)));
        QTRY_VERIFY(pane->property("asking").toBool());
        QQuickItem *renameField = window->activeFocusItem();
        QVERIFY(renameField);
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(!pane->property("editingPath").toBool());
        QCOMPARE(window->activeFocusItem(), renameField);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());

        // 5) Ctrl+L does not fire while HelpOverlay (helpVisible) is open.
        window->setProperty("helpVisible", true);
        QTRY_VERIFY(window->property("helpVisible").toBool());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QVERIFY(!pane->property("editingPath").toBool());
        window->setProperty("helpVisible", false);
        QTRY_VERIFY(!window->property("helpVisible").toBool());

        closeAndFlush(window);
    }

    void columnsKeepActiveColumnVisibleInNarrowAndMediumViewports_data()
    {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("ltr") << false;
        QTest::newRow("rtl") << true;
    }

    void columnsKeepActiveColumnVisibleInNarrowAndMediumViewports()
    {
        QFETCH(bool, mirrored);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QVERIFY(QDir(home.path()).mkpath("Pictures/sub"));
        write(home.filePath("Pictures/sub/nested.txt"), "x");
        write(home.filePath("Pictures/photo.png"), "x");
        Backend backend(home.path());
        backend.navigate(home.filePath("Pictures"));
        QTRY_COMPARE(backend.folder()->rowCount(), 2);

        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", home.path()}});
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                id: win
                property bool mirrored
                width: 315; height: 500; visible: true
                property alias cursor: columns.currentIndex
                QtObject {
                    id: mockPane
                    readonly property var current: columns.selected
                    readonly property bool inTrash: false
                    readonly property int currentIndex: columns.currentIndex
                    readonly property var paneBackend: backend
                    readonly property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [{ name: "Media Viewer", id: "mv", isDefault: true }, { name: "Other", id: "o", isDefault: false }] }
                        function defaultAppName() { return "Media Viewer" }
                    }
                }
                Item {
                    anchors.fill: parent
                    LayoutMirroring.enabled: win.mirrored
                    LayoutMirroring.childrenInherit: true
                    FolderColumns {
                        id: columns
                        objectName: "columns"
                        anchors.fill: parent
                        detailsPane: mockPane
                    }
                }
                function scrollOldest() {
                    const flick = Array.from(columns.children).find(c => c.contentX !== undefined)
                    flick.contentX = win.mirrored ? flick.contentWidth - flick.width : 0
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsViewportTest.qml"));
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{"mirrored", mirrored}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *columns = window->findChild<QQuickItem *>("columns");
        QVERIFY(columns);

        const auto findList = [&](const QString &path) -> QQuickItem * {
            QQuickItem *found = nullptr;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (found)
                    return;
                if (item->inherits("QQuickListView")) {
                    auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                    if (model && model->path() == path) {
                        found = item;
                        return;
                    }
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(columns);
            return found;
        };
        const auto detailsItem = [&]() -> QQuickItem * {
            return columns->property("details").value<QQuickItem *>();
        };
        const auto xInColumns = [&](QQuickItem *item) {
            return item->mapToItem(columns, QPointF(0, 0)).x();
        };

        QQuickItem *here = findList(home.filePath("Pictures"));
        QVERIFY(here);
        const int fileRow = backend.folder()->indexOf("photo.png");
        const int dirRow = backend.folder()->indexOf("sub");
        QVERIFY(fileRow >= 0 && dirRow >= 0);

        // 1. Narrow viewport (~315 px, e.g. 511 px tiled window minus sidebar):
        // selecting a file hides detailsColumn so `here` stays fully visible;
        // selecting a subfolder never pushes `here` past the leading edge.
        root->setProperty("cursor", fileRow);
        QCoreApplication::processEvents();
        QVERIFY(!detailsItem());
        QTRY_VERIFY2(xInColumns(here) >= 0.0 && xInColumns(here) + here->width() <= columns->width() + 0.5,
                     qPrintable(QString("narrow file: here=[%1,%2] in [0,%3]")
                                    .arg(xInColumns(here)).arg(xInColumns(here) + here->width()).arg(columns->width())));

        root->setProperty("cursor", dirRow);
        QCoreApplication::processEvents();
        QTRY_VERIFY2(xInColumns(here) >= 0.0 && xInColumns(here) + here->width() <= columns->width() + 0.5,
                     qPrintable(QString("narrow folder: here=[%1,%2] in [0,%3]")
                                    .arg(xInColumns(here)).arg(xInColumns(here) + here->width()).arg(columns->width())));

        // 2. Medium viewport (~684 px, default 875x600 chooser minus sidebar):
        // detailsColumn fits beside `here`, fills the remaining width, and
        // scrolls past the ancestor column completely instead of leaving a
        // half-clipped fragment beside the sidebar.
        window->resize(684, 500);
        root->setProperty("cursor", fileRow);
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QTRY_COMPARE(detailsItem()->width(), 684.0 - 261.0);
        QTRY_VERIFY2(mirrored ? qAbs(xInColumns(here) + here->width() - 684.0) < 1.0
                              : qAbs(xInColumns(here)) < 1.0,
                     qPrintable(QString("medium: here=[%1,%2]").arg(xInColumns(here)).arg(xInColumns(here) + here->width())));
        QQuickItem *ancestor = nullptr;
        QTRY_VERIFY((ancestor = findList(home.path())) != nullptr);
        if (mirrored)
            QTRY_VERIFY2(xInColumns(ancestor) >= 684.0 - 0.5,
                         qPrintable(QString("medium rtl ancestor clipped at x=%1").arg(xInColumns(ancestor))));
        else
            QTRY_VERIFY2(xInColumns(ancestor) + ancestor->width() <= 0.5,
                         qPrintable(QString("medium ltr ancestor clipped at right=%1").arg(xInColumns(ancestor) + ancestor->width())));

        // Scrolling back to the oldest ancestor still brings it fully into view.
        QMetaObject::invokeMethod(root.get(), "scrollOldest");
        QTRY_VERIFY2(xInColumns(ancestor) >= -0.5 && xInColumns(ancestor) + ancestor->width() <= 684.5,
                     qPrintable(QString("scrolled ancestor=[%1,%2]").arg(xInColumns(ancestor)).arg(xInColumns(ancestor) + ancestor->width())));

        // 3. Wide viewport (~1089 px, default 1280 window minus sidebar):
        // ancestor + here + detailsColumn all fit whole without clipping.
        window->resize(1089, 500);
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QTRY_COMPARE(detailsItem()->width(), 1089.0 - 2.0 * 261.0);
        QTRY_VERIFY2(xInColumns(ancestor) >= -0.5 && xInColumns(ancestor) + ancestor->width() <= 1089.5,
                     qPrintable(QString("wide ancestor=[%1,%2]").arg(xInColumns(ancestor)).arg(xInColumns(ancestor) + ancestor->width())));

        // 4. Shrinking back to narrow while `Opens with` in detailsColumn has
        // keyboard focus unloads detailsColumn and returns focus to `here`.
        window->resize(684, 500);
        QTRY_VERIFY(detailsItem() && detailsItem()->property("takesKeyboard").toBool());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QMetaObject::invokeMethod(detailsItem(), "focusKeyboard");
        QTRY_VERIFY(detailsItem()->property("hasKeyboard").toBool());
        QVERIFY(!here->hasActiveFocus());
        window->resize(315, 500);
        QTRY_VERIFY(!detailsItem());
        QTRY_VERIFY(here->hasActiveFocus());
    }

    void helpOverlayFitsWithoutTruncationAndScrollsWhenCompact()
    {
        QTemporaryDir dir;
        const auto configEnv = envGuard("XDG_CONFIG_HOME", dir.path());
        QDir(dir.path()).mkpath("omarchy");
        const QString shellPath = dir.filePath("omarchy/shell.toml");
        write(shellPath, "[font]\nbase-size = 12\n");

        Theme theme(dir.filePath("theme"));
        theme.followSystemFont();
        QCOMPARE(theme.textScale(), 1.0);
        QmlTestHost host(nullptr, false);
        host.setContextProperty("theme", &theme);

        QVERIFY2(host.loadData(R"qml(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                id: win
                width: 1280
                height: 800
                visible: true
                HelpOverlay {
                    id: overlay
                    objectName: "overlay"
                    anchors.fill: parent
                }
            }
        )qml", QUrl("qrc:/FolioUI/")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);

        auto *overlay = window->findChild<QQuickItem *>("overlay");
        QVERIFY(overlay);
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));

        // Repeater delegates live in the visual tree (childItems) rather than
        // QObject's child tree, so walk childItems() recursively.
        auto allItems = [](QQuickItem *start) {
            QList<QQuickItem *> result;
            QList<QQuickItem *> stack{start};
            while (!stack.isEmpty()) {
                QQuickItem *item = stack.takeLast();
                result << item;
                for (QQuickItem *child : item->childItems())
                    stack << child;
            }
            return result;
        };
        auto findFlick = [&]() -> QQuickItem * {
            for (QQuickItem *child : allItems(overlay)) {
                if (child->inherits("QQuickFlickable"))
                    return child;
            }
            return nullptr;
        };
        auto findScrollBar = [&]() -> QQuickItem * {
            for (QQuickItem *child : allItems(overlay)) {
                if (child->inherits("QQuickScrollBar"))
                    return child;
            }
            return nullptr;
        };
        auto findDescriptions = [&]() {
            QList<QQuickItem *> result;
            for (QQuickItem *child : allItems(overlay)) {
                if (child->objectName() == "shortcutDescription")
                    result << child;
            }
            return result;
        };

        // At 1280x800 (Folio's default size), two balanced columns expand past
        // the old 400 px column cap with no horizontal overflow; when the window
        // is wide enough for the installed font's natural two-column width
        // (<= 1280 on Omarchy's monospace font; wider on bare container fallback
        // fonts), no shortcut description truncates.
        QTRY_COMPARE(overlay->property("columnCount").toInt(), 2);
        QCoreApplication::processEvents();
        QQuickItem *flick = findFlick();
        QVERIFY(flick);
        QQuickItem *card = flick->parentItem();
        QVERIFY(card);
        QQuickItem *scrollBar = findScrollBar();
        QVERIFY(scrollBar);
        auto *thumb = scrollBar->property("contentItem").value<QQuickItem *>();
        QVERIFY(thumb);
        QVERIFY2(card->width() > 900, qPrintable(QString("card stayed narrow at %1").arg(card->width())));
        QVERIFY2(flick->property("contentWidth").toReal() <= flick->width() + 0.5,
                 qPrintable(QString("horizontal overflow at 1280x800: contentWidth=%1 width=%2")
                                .arg(flick->property("contentWidth").toReal()).arg(flick->width())));
        QCOMPARE(thumb->isVisible(), flick->property("contentHeight").toReal() > flick->height());
        QQuickItem *contentCol = nullptr;
        for (QQuickItem *child : flick->property("contentItem").value<QQuickItem *>()->childItems()) {
            if (child->implicitWidth() > 0) {
                contentCol = child;
                break;
            }
        }
        QVERIFY(contentCol);
        const int naturalWidth = qMax(1280, qCeil(contentCol->implicitWidth()) + 96);
        if (window->width() < naturalWidth) {
            window->resize(naturalWidth, 800);
            QTRY_VERIFY(card->width() >= contentCol->implicitWidth() + 47);
            QCoreApplication::processEvents();
        }
        const auto descriptions = findDescriptions();
        QVERIFY2(descriptions.size() >= 30, qPrintable(QString("only %1 descriptions found").arg(descriptions.size())));
        for (QQuickItem *desc : descriptions) {
            QVERIFY2(!desc->property("truncated").toBool(),
                     qPrintable(QString("truncated at %1x800: \"%2\" (width=%3, implicitWidth=%4)")
                                    .arg(window->width())
                                    .arg(desc->property("text").toString())
                                    .arg(desc->width())
                                    .arg(desc->implicitWidth())));
        }

        // At 480x480 (narrow window), it collapses cleanly to 1 column with no
        // horizontal overflow and immediately shows the scroll bar when tall.
        window->resize(480, 480);
        QTRY_COMPARE(overlay->property("columnCount").toInt(), 1);
        QCoreApplication::processEvents();
        QVERIFY2(card->width() <= 480, qPrintable(QString("card width %1 > 480").arg(card->width())));
        QVERIFY2(card->height() <= 480, qPrintable(QString("card height %1 > 480").arg(card->height())));
        QVERIFY2(flick->property("contentWidth").toReal() <= flick->width() + 0.5,
                 qPrintable(QString("horizontal overflow at 480x480: contentWidth=%1 width=%2")
                                .arg(flick->property("contentWidth").toReal()).arg(flick->width())));
        for (QQuickItem *desc : findDescriptions()) {
            QQuickItem *row = desc->parentItem();
            QVERIFY(row);
            const QPointF rightEdge = row->mapToItem(card, QPointF(row->width(), 0));
            QVERIFY2(rightEdge.x() <= card->width() + 0.5,
                     qPrintable(QString("row overflows card at 480x480: right=%1 cardWidth=%2")
                                    .arg(rightEdge.x()).arg(card->width())));
        }
        QVERIFY(flick->property("contentHeight").toReal() > flick->height());
        QTRY_VERIFY(thumb->isVisible());

        // At larger text scale (1.25x) on 1280x800, columnCount drops to 1 so
        // descriptions still don't truncate and the scroll bar stays visible.
        window->resize(1280, 800);
        const QString tmp = dir.filePath("shell.tmp");
        write(tmp, "[font]\nbase-size = 15\n");
        QCOMPARE(::rename(QFile::encodeName(tmp).constData(), QFile::encodeName(shellPath).constData()), 0);
        QTRY_COMPARE_WITH_TIMEOUT(theme.textScale(), 1.25, 2000);
        QTRY_COMPARE(overlay->property("columnCount").toInt(), 1);
        QCoreApplication::processEvents();
        for (QQuickItem *desc : findDescriptions()) {
            QVERIFY2(!desc->property("truncated").toBool(),
                     qPrintable(QString("truncated at 1280x800 1.25x: \"%1\"").arg(desc->property("text").toString())));
        }
        QTRY_VERIFY(thumb->isVisible());

        // A single-group overlay (like PreviewWindow) never creates empty
        // columns even on a window wide enough for multiple columns.
        window->resize(1600, 760);
        QTRY_COMPARE(overlay->property("columnCount").toInt(), 2);
        QVariantList singleGroup{
            QVariantMap{
                {"title", "Preview"},
                {"shortcuts", QVariantList{
                    QVariantList{"Previous / next file", QVariantList{QVariantList{"←"}, QVariantList{"→"}}},
                    QVariantList{"Back / ahead 5 seconds", QVariantList{QVariantList{"Shift", "←"}, QVariantList{"Shift", "→"}}},
                }},
            }
        };
        overlay->setProperty("groups", singleGroup);
        QTRY_COMPARE(overlay->property("columnCount").toInt(), 1);
        QCoreApplication::processEvents();
        for (QQuickItem *desc : findDescriptions()) {
            QVERIFY2(!desc->property("truncated").toBool(),
                     qPrintable(QString("preview description truncated: %1").arg(desc->property("text").toString())));
        }
        QTRY_VERIFY(!thumb->isVisible());
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    void newFolderCancelCleansUpEmptyFolderAndUndo()
    {
        QTemporaryDir dir, data;
        const auto restore = dataHomeAt(data.path());
        QVERIFY(QDir(dir.path()).mkdir("created-dir"));
        FileOps::forgetHistory();

        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("columns"), QSize(900, 640), 1);
        QVERIFY(f.ready);
        Backend *backend = f.backend;
        QQuickWindow *window = f.window;
        QQuickItem *pane = f.pane;
        QCoreApplication::processEvents();
        auto *fileOps = pane->property("paneFileOps").value<FileOps *>();
        QVERIFY(fileOps);
        QMetaObject::invokeMethod(pane, "focusView");
        QTRY_VERIFY(pane->property("fileKeys").toBool());

        const auto typeText = [&](const char *text) {
            for (const char *p = text; *p; ++p)
                QTest::keyClick(window, *p);
        };

        // 1. Ctrl+Shift+N opens the dialog pre-filled without touching disk or
        // undo history; a clashing name shows an inline error, and Escape closes
        // cleanly leaving both disk and undo untouched.
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder")));
        QCOMPARE(fileOps->undoName(), QString());
        QQuickItem *field = window->activeFocusItem();
        QVERIFY(field);
        QCOMPARE(field->property("text").toString(), QString("Untitled Folder"));
        typeText("created-dir");
        QCOMPARE(field->property("text").toString(), QString("created-dir"));
        QTest::keyClick(window, Qt::Key_Return);
        QCoreApplication::processEvents();
        QVERIFY(pane->property("asking").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder")));
        QVERIFY(QFileInfo(dir.filePath("created-dir")).isDir());
        QCOMPARE(fileOps->undoName(), QString());

        // 2. Ctrl+Shift+N -> immediate Escape leaves disk, earlier undo, and
        // redo history completely untouched.
        write(dir.filePath("a.txt"), "x");
        QCOMPARE(fileOps->rename(dir.filePath("a.txt"), "b.txt"), QString());
        QCOMPARE(fileOps->undoName(), QString("Undo Rename"));
        QTRY_VERIFY(pane->property("fileKeys").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder")));
        QCOMPARE(fileOps->undoName(), QString("Undo Rename"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder")));
        QCOMPARE(fileOps->undoName(), QString("Undo Rename"));

        fileOps->undo();
        QTRY_VERIFY(fileOps->busy().isEmpty());
        QVERIFY(QFileInfo::exists(dir.filePath("a.txt")));
        QTRY_VERIFY(pane->property("fileKeys").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(pane->property("asking").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder")));
        fileOps->redo();
        QTRY_VERIFY(fileOps->busy().isEmpty());
        QVERIFY(QFileInfo::exists(dir.filePath("b.txt")));

        // 3. Ctrl+Shift+N -> Enter accepts the default "Untitled Folder".
        QTRY_VERIFY(pane->property("fileKeys").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(pane->property("asking").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(QFileInfo(dir.filePath("Untitled Folder")).isDir());
        QCOMPARE(fileOps->undoName(), QString("Undo New Folder"));

        // 4. Ctrl+Shift+N -> type new name -> Enter creates the folder in a
        // single MakingFolder undo step so one Ctrl+Z removes it directly
        // instead of renaming back to "Untitled Folder 2".
        QTRY_VERIFY(pane->property("fileKeys").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder 2")));
        typeText("my-folder");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(QFileInfo(dir.filePath("my-folder")).isDir());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder 2")));
        QCOMPARE(fileOps->undoName(), QString("Undo New Folder"));
        fileOps->undo();
        QTRY_VERIFY(fileOps->busy().isEmpty());
        QVERIFY(!QFileInfo::exists(dir.filePath("my-folder")));
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder 2")));
        fileOps->redo();
        QTRY_VERIFY(fileOps->busy().isEmpty());
        QVERIFY(QFileInfo(dir.filePath("my-folder")).isDir());

        // 5. Regular rename cancel never removes the folder, navigating away
        // dismisses an open New Folder dialog, and invalid names are refused
        // without creating anything.
        QMetaObject::invokeMethod(pane, "renameFolder", Q_ARG(QVariant, dir.filePath("created-dir")));
        QTRY_VERIFY(pane->property("asking").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(QFileInfo(dir.filePath("created-dir")).isDir());
        QCOMPARE(fileOps->createFolder(dir.path(), "a/b"), QString("A name can't contain \"/\"."));
        QCOMPARE(fileOps->createFolder(dir.path(), "   "), QString());

        QVERIFY(QMetaObject::invokeMethod(pane, "openNewFolder", Q_ARG(QVariant, dir.path())));
        QTRY_VERIFY(pane->property("asking").toBool());
        backend->navigate(dir.filePath("created-dir"));
        QTRY_VERIFY(!pane->property("asking").toBool());
        QVERIFY(!QFileInfo::exists(dir.filePath("Untitled Folder 2")));

        closeAndFlush(window);

        // 6. Full 50-entry undo stack is never disturbed by suggesting a name,
        // and createFolder pushes a single undoable MakingFolder entry.
        FileOps::forgetHistory();
        QTemporaryDir multi;
        QVERIFY(multi.isValid());
        FileOps opsA;
        QString cur = multi.filePath("counter-0.txt");
        write(cur, "x");
        for (int i = 1; i <= 50; ++i) {
            const QString nextName = QString("counter-%1.txt").arg(i);
            QCOMPARE(opsA.rename(cur, nextName), QString());
            cur = multi.filePath(nextName);
        }
        QCOMPARE(opsA.suggestNewFolderName(multi.path()), QString("Untitled Folder"));
        for (int i = 50; i >= 1; --i) {
            QCOMPARE(opsA.undoName(), QString("Undo Rename"));
            opsA.undo();
            QTRY_VERIFY(QFileInfo::exists(multi.filePath(QString("counter-%1.txt").arg(i - 1))) && opsA.busy().isEmpty());
        }
        QCOMPARE(opsA.undoName(), QString());
    }

    void previewCopiesSelectedTextWithoutMovingFocus()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("sample.txt");
        write(path, "before selected after");
        Previewer previewer([](const QString &) -> QString { return {}; });
        previewer.start(path, false, "name");

        Theme theme(dir.filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", &previewer);
        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewWindow.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *body = nullptr;
        QTRY_VERIFY((body = window->findChild<QQuickItem *>("previewText")) != nullptr);
        QTRY_COMPARE(body->property("text").toString(), QString("before selected after"));
        QVERIFY(QMetaObject::invokeMethod(body, "select", 7, 15));
        QVERIFY(!body->hasActiveFocus());

        auto *clipboard = QGuiApplication::clipboard();
        clipboard->setText("previous clipboard contents");
        window->setProperty("helpVisible", true);
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(clipboard->text(), QString("previous clipboard contents"));

        window->setProperty("helpVisible", false);
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(clipboard->text(), QString("selected"));
        QVERIFY(!body->hasActiveFocus());

        QVERIFY(QMetaObject::invokeMethod(body, "deselect"));
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(clipboard->text(), QString("selected"));
    }

    void fileMenuAndPreviewWindowHandleInvalidLinks()
    {
        QTemporaryDir dir;
        const QString realTxt = dir.filePath("real.txt");
        const QString brokenTxt = dir.filePath("broken.txt");
        const QString loopA = dir.filePath("loop-a");
        const QString loopB = dir.filePath("loop-b");
        write(realTxt, "hello");
        QVERIFY(QFile::link("/nonexistent/missing.txt", brokenTxt));
        QVERIFY(QFile::link("loop-b", loopA));
        QVERIFY(QFile::link("loop-a", loopB));

        const QMimeDatabase mimes;
        const FolderModel::Entry realEntry = FolderModel::entryFor(QFileInfo(realTxt), mimes);
        const FolderModel::Entry brokenEntry = FolderModel::entryFor(QFileInfo(brokenTxt), mimes);
        const FolderModel::Entry loopEntry = FolderModel::entryFor(QFileInfo(loopA), mimes);

        // FileMenu hides Open for invalid links while keeping Preview available
        // (matching Space in FolderPane) so users can inspect broken link targets in List/Grid views.
        {
            Backend backend(dir.path());
            Theme theme(dir.filePath("theme"));
            FileOps fileOps;
            Places places(dir.path());
            Plugins plugins("en", {}, dir.filePath("folio.conf"));
            QQmlEngine engine;
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("fileOps", &fileOps);
            engine.rootContext()->setContextProperty("places", &places);
            engine.rootContext()->setContextProperty("plugins", &plugins);
            engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
            engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
            QQmlComponent component(&engine);
            component.setData("import QtQuick\n"
                              "Window {\n"
                              "    width: 800; height: 600; visible: true\n"
                              "    FileMenu { id: menu }\n"
                              "    function entries(target, folder) {\n"
                              "        menu.show(target, folder)\n"
                              "        const shown = []\n"
                              "        for (let i = 0; i < menu.count; ++i) {\n"
                              "            const entry = menu.itemAt(i)\n"
                              "            if (entry && entry.visible) shown.push(entry.text || (entry.subMenu ? entry.subMenu.title : '-'))\n"
                              "        }\n"
                              "        menu.close()\n"
                              "        return shown\n"
                              "    }\n"
                              "}\n",
                              QUrl::fromLocalFile(sourceFolder() + "/FileMenuInvalidLinkTest.qml"));
            std::unique_ptr<QObject> window(component.create());
            QVERIFY2(window, qPrintable(component.errorString()));

            const auto entries = [&](const FolderModel::Entry &entry) {
                QVariant shown;
                QMetaObject::invokeMethod(window.get(), "entries", Q_RETURN_ARG(QVariant, shown),
                                          Q_ARG(QVariant, FolderModel::toMap(entry)), Q_ARG(QVariant, dir.path()));
                return shown.toStringList();
            };

            const QStringList realMenu = entries(realEntry);
            QVERIFY2(realMenu.contains("Preview"), qPrintable(realMenu.join(", ")));
            QVERIFY2(realMenu.contains("Open With"), qPrintable(realMenu.join(", ")));

            for (const FolderModel::Entry &invalid : {brokenEntry, loopEntry}) {
                const QStringList shown = entries(invalid);
                QVERIFY2(shown.contains("Preview"), qPrintable(shown.join(", ")));
                QVERIFY2(!shown.contains("Open"), qPrintable(shown.join(", ")));
                QVERIFY2(!shown.contains("Open With"), qPrintable(shown.join(", ")));
                QVERIFY2(!shown.isEmpty() && shown.first() != "-", qPrintable(shown.join(", ")));
            }
        }

        // Previewer & PreviewWindow show invalid links cleanly without "Press ⏎ to open it." or opening on Return.
        const QString homeBrokenTxt = dir.filePath("home-broken.txt");
        QVERIFY(QFile::link(QDir::homePath() + "/nonexistent-folio-target.txt", homeBrokenTxt));

        int openCalls = 0;
        Previewer previewer([&](const QString &) -> QString {
            ++openCalls;
            return {};
        });
        QSignalSpy opened(&previewer, &Previewer::opened);
        previewer.start(brokenTxt, false, "name");
        QCOMPARE(previewer.item().value("kind").toString(), QString("broken"));
        QVERIFY(previewer.item().value("invalidLink").toBool());
        QCOMPARE(previewer.item().value("linkTarget").toString(), QString("/nonexistent/missing.txt"));
        previewer.open();
        QCOMPARE(openCalls, 0);
        QCOMPARE(opened.count(), 0);

        Theme theme(dir.filePath("theme"));
        Thumbnails thumbnails(dir.filePath("cache"), {dir.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("previewer", &previewer);
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine, QUrl("qrc:/FolioUI/PreviewWindow.qml"));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));

        auto collectVisibleText = [](QObject *root) {
            QStringList texts;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (!item || !item->isVisible())
                    return;
                const QVariant text = item->property("text");
                if (text.isValid() && !text.toString().isEmpty())
                    texts << text.toString();
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                walk(win->contentItem());
            return texts.join('\n');
        };

        auto *openButton = window->findChild<QObject *>("openButton");
        auto *openShortcut = window->findChild<QObject *>("openShortcut");
        QVERIFY(openButton);
        QVERIFY(openShortcut);

        // Broken symlink: shows "Broken link" and target, no dead open prompt, Open button & Return shortcut disabled.
        QTRY_VERIFY(window->property("invalidLink").toBool());
        QVERIFY(!openButton->property("enabled").toBool());
        QVERIFY(!openShortcut->property("enabled").toBool());
        QTRY_VERIFY2(collectVisibleText(window.get()).contains("/nonexistent/missing.txt"),
                     qPrintable(collectVisibleText(window.get())));
        const QString brokenText = collectVisibleText(window.get());
        QVERIFY2(brokenText.contains("Broken link"), qPrintable(brokenText));
        QVERIFY2(brokenText.contains("Target"), qPrintable(brokenText));
        QVERIFY2(!brokenText.contains("Press ⏎ to open it."), qPrintable(brokenText));

        // Symlink loop: shows "Link loop" and target, Open disabled, open() still refuses to launch.
        previewer.show(loopA);
        QTRY_COMPARE(previewer.item().value("kind").toString(), QString("loop"));
        QVERIFY(window->property("invalidLink").toBool());
        QVERIFY(!openButton->property("enabled").toBool());
        QVERIFY(!openShortcut->property("enabled").toBool());
        QTRY_VERIFY2(collectVisibleText(window.get()).contains("loop-b"),
                     qPrintable(collectVisibleText(window.get())));
        const QString loopText = collectVisibleText(window.get());
        QVERIFY2(loopText.contains("Link loop"), qPrintable(loopText));
        QVERIFY2(loopText.contains("Target"), qPrintable(loopText));
        QVERIFY2(!loopText.contains("Press ⏎ to open it."), qPrintable(loopText));
        previewer.open();
        QCOMPARE(openCalls, 0);

        // Broken symlink targeting inside $HOME formats with "~" like PreviewPane.
        previewer.show(homeBrokenTxt);
        QTRY_VERIFY2(collectVisibleText(window.get()).contains("~/nonexistent-folio-target.txt"),
                     qPrintable(collectVisibleText(window.get())));

        // Normal file: Open button & Return shortcut re-enabled, and Previewer::open() launches it.
        previewer.show(realTxt);
        QTRY_VERIFY(!window->property("invalidLink").toBool());
        QVERIFY(!previewer.item().value("invalidLink").toBool());
        QVERIFY(openButton->property("enabled").toBool());
        QVERIFY(openShortcut->property("enabled").toBool());
        window.reset();
        previewer.open();
        QCOMPARE(openCalls, 1);
        QCOMPARE(opened.count(), 1);
    }

    void lazyClashDialogFocusesAndHandlesKeyboard()
    {
        QTemporaryDir from, to;
        write(from.filePath("a.txt"), "new-a");
        write(from.filePath("b.txt"), "new-b");
        write(to.filePath("a.txt"), "old-a");
        write(to.filePath("b.txt"), "old-b");

        FileOps fileOps;
        Theme theme(slotConfig->filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("theme", &theme);

        auto host = createLazyDialogHost(engine, QStringLiteral("qrc:/FolioUI/ClashDialog.qml"),
                                         QStringLiteral("!!fileOps.clash.name"), true);
        QVERIFY(host.window && host.fallback->hasActiveFocus());

        auto triggerClash = [&] {
            fileOps.copy({from.filePath("a.txt"), from.filePath("b.txt")});
            fileOps.paste(to.path());
            QTRY_VERIFY(host.loader->property("item").value<QQuickItem *>() != nullptr);
            QCoreApplication::processEvents();
        };

        auto focusedText = [&] {
            return host.window->activeFocusItem() ? host.window->activeFocusItem()->property("text").toString() : QString();
        };

        // First open: Keep Both is focused immediately and Escape cancels without clicking.
        triggerClash();
        auto *dialog = host.loader->property("item").value<QQuickItem *>();
        QVERIFY(dialog);
        QVERIFY(dialog->hasActiveFocus());
        QCOMPARE(focusedText(), QStringLiteral("Keep Both"));
        QTest::keyClick(host.window, Qt::Key_Escape);
        QTRY_VERIFY(fileOps.clash().isEmpty());
        QTRY_VERIFY(host.fallback->hasActiveFocus());

        // Subsequent open: Tab / Shift+Tab stay inside the dialog and Return answers each clash.
        triggerClash();
        dialog = host.loader->property("item").value<QQuickItem *>();
        QVERIFY(dialog);
        QVERIFY(dialog->hasActiveFocus());
        QCOMPARE(focusedText(), QStringLiteral("Keep Both"));

        QTest::keyClick(host.window, Qt::Key_Tab);
        QCoreApplication::processEvents();
        QVERIFY(dialog->hasActiveFocus());
        QVERIFY(focusedText() != QStringLiteral("Keep Both"));

        QTest::keyClick(host.window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QCOMPARE(focusedText(), QStringLiteral("Keep Both"));

        QTest::keyClick(host.window, Qt::Key_Return);
        QTRY_COMPARE(fileOps.clash().value("name").toString(), QStringLiteral("b.txt"));
        QCoreApplication::processEvents();
        QCOMPARE(focusedText(), QStringLiteral("Keep Both"));

        QSignalSpy done(&fileOps, &FileOps::done);
        QTest::keyClick(host.window, Qt::Key_Return);
        QTRY_VERIFY(fileOps.clash().isEmpty());
        QTRY_VERIFY(done.count() >= 1);
        QTRY_VERIFY(host.fallback->hasActiveFocus());
        QVERIFY(QFileInfo::exists(to.filePath("a (copy).txt")));
        QVERIFY(QFileInfo::exists(to.filePath("b (copy).txt")));
        host.window->close();
    }

    void fileMenuPassesResolvedMimeToAppsForAndDefaultAppName()
    {
        QTemporaryDir home;
        Theme theme(home.filePath("theme"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}});
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 800; height: 600; visible: true
                property var appsForCalls: []
                property var defaultAppCalls: []
                property var backend: QtObject {
                    property string path: "/tmp"
                    property var details: ({})
                    property var folder: QtObject {
                        property int selectedCount: 0
                        property bool showHidden: false
                        function isSelected() { return false }
                        function selectedPaths() { return [] }
                        function indexOfPath() { return -1 }
                    }
                    function open() {}
                    function togglePreview() {}
                    function perform() {}
                }
                property var fileOps: QtObject {
                    property string undoName: ""
                    property bool canPaste: false
                    function inTrash() { return false }
                    function shiftHeld() { return false }
                    function canExtract() { return false }
                    function canBurn() { return false }
                    function burnTargets() { return [] }
                    function canSetExecutable() { return false }
                    function executable() { return false }
                    function appsFor(path, mime) {
                        win.appsForCalls.push({ path: path, mime: mime === undefined ? "<undefined>" : mime })
                        if (mime === "text/x-shellscript")
                            return [{ name: "Code", id: "code", isDefault: true }, { name: "Plain", id: "plain", isDefault: false }]
                        if (mime === "text/plain")
                            return [{ name: "Plain", id: "plain", isDefault: true }, { name: "Notes", id: "notes", isDefault: false }]
                        return []
                    }
                    function defaultAppName(mime) {
                        win.defaultAppCalls.push(mime === undefined ? "<undefined>" : mime)
                        if (mime === "text/x-shellscript") return "Code"
                        if (mime === "text/plain") return "Plain"
                        return ""
                    }
                }
                property var plugins: QtObject {
                    function actionsFor() { return [] }
                }
                property var places: QtObject {
                    function isPinned() { return false }
                    function hiddenFromHome() { return false }
                }
                FileMenu { id: menu }
                function inspect(target, folder, details) {
                    win.appsForCalls = []
                    win.defaultAppCalls = []
                    win.backend.details = details
                    menu.show(target, folder)
                    let openText = ""
                    let hasOpenWith = false
                    for (let i = 0; i < menu.count; ++i) {
                        const entry = menu.itemAt(i)
                        if (!entry || !entry.visible) continue
                        if (entry.subMenu && entry.subMenu.title === "Open With")
                            hasOpenWith = true
                        else if (!openText && entry.text && entry.text.startsWith("Open"))
                            openText = entry.text
                    }
                    const result = {
                        appsForCalls: win.appsForCalls,
                        defaultAppCalls: win.defaultAppCalls,
                        openText: openText,
                        hasOpenWith: hasOpenWith,
                        targetMime: menu.targetMime
                    }
                    menu.close()
                    return result
                }
                function updateDetailsWhileClosed(details) {
                    const beforeApps = win.appsForCalls.length
                    const beforeDefault = win.defaultAppCalls.length
                    win.backend.details = details
                    return {
                        appsForCount: win.appsForCalls.length - beforeApps,
                        defaultAppCount: win.defaultAppCalls.length - beforeDefault
                    }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/FileMenuMimeTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));

        const auto inspect = [&](const QVariantMap &target, const QString &folder, const QVariantMap &details) {
            QVariant out;
            QMetaObject::invokeMethod(window.get(), "inspect", Q_RETURN_ARG(QVariant, out),
                                      Q_ARG(QVariant, target), Q_ARG(QVariant, folder), Q_ARG(QVariant, details));
            return out.toMap();
        };

        // 1. Target with listing MIME (no matching backend.details): passes target.mime
        //    to both appsFor() and defaultAppName(), never omitting knownMime.
        {
            const QVariantMap res = inspect(
                {{"path", "/tmp/notes.txt"}, {"name", "notes.txt"}, {"isDir", false}, {"mime", "text/plain"}},
                "/tmp", {});
            const QVariantList appsCalls = res.value("appsForCalls").toList();
            const QVariantList defaultCalls = res.value("defaultAppCalls").toList();
            QVERIFY(!appsCalls.isEmpty());
            QVERIFY(!defaultCalls.isEmpty());
            QCOMPARE(appsCalls.last().toMap().value("path").toString(), QString("/tmp/notes.txt"));
            QCOMPARE(appsCalls.last().toMap().value("mime").toString(), QString("text/plain"));
            QCOMPARE(defaultCalls.last().toString(), QString("text/plain"));
            QCOMPARE(res.value("openText").toString(), QString("Open With Plain"));
            QVERIFY(res.value("hasOpenWith").toBool());
        }

        // 2. When backend.details has a sniffed MIME for the same target, both
        //    Open and Open With receive that resolved MIME and agree.
        {
            const QVariantMap res = inspect(
                {{"path", "/tmp/script"}, {"name", "script"}, {"isDir", false}, {"mime", "application/octet-stream"}},
                "/tmp", {{"path", "/tmp/script"}, {"mime", "text/x-shellscript"}});
            const QVariantList appsCalls = res.value("appsForCalls").toList();
            const QVariantList defaultCalls = res.value("defaultAppCalls").toList();
            QVERIFY(!appsCalls.isEmpty());
            QVERIFY(!defaultCalls.isEmpty());
            QCOMPARE(appsCalls.last().toMap().value("mime").toString(), QString("text/x-shellscript"));
            QCOMPARE(defaultCalls.last().toString(), QString("text/x-shellscript"));
            QCOMPARE(res.value("openText").toString(), QString("Open With Code"));
            QVERIFY(res.value("hasOpenWith").toBool());
        }

        // 3. Stale backend.details for a different path never overrides target.mime.
        {
            const QVariantMap res = inspect(
                {{"path", "/tmp/notes.txt"}, {"name", "notes.txt"}, {"isDir", false}, {"mime", "text/plain"}},
                "/tmp", {{"path", "/tmp/other.sh"}, {"mime", "text/x-shellscript"}});
            const QVariantList appsCalls = res.value("appsForCalls").toList();
            const QVariantList defaultCalls = res.value("defaultAppCalls").toList();
            QCOMPARE(appsCalls.last().toMap().value("mime").toString(), QString("text/plain"));
            QCOMPARE(defaultCalls.last().toString(), QString("text/plain"));
            QCOMPARE(res.value("openText").toString(), QString("Open With Plain"));
        }

        // 4. A folder target without an explicit mime still passes inode/directory.
        {
            const QVariantMap res = inspect(
                {{"path", "/tmp/docs"}, {"name", "docs"}, {"isDir", true}},
                "/tmp", {});
            const QVariantList appsCalls = res.value("appsForCalls").toList();
            QCOMPARE(appsCalls.size(), 1);
            QCOMPARE(appsCalls.first().toMap().value("mime").toString(), QString("inode/directory"));
            QCOMPARE(res.value("openText").toString(), QString("Open Folder"));
        }

        // 5. A file target with missing/empty mime defaults to application/octet-stream
        //    so appsFor() never falls back to synchronous content sniffing.
        {
            const QVariantMap res = inspect(
                {{"path", "/tmp/unknown"}, {"name", "unknown"}, {"isDir", false}},
                "/tmp", {});
            const QVariantList appsCalls = res.value("appsForCalls").toList();
            const QVariantList defaultCalls = res.value("defaultAppCalls").toList();
            QCOMPARE(appsCalls.size(), 1);
            QCOMPARE(appsCalls.first().toMap().value("mime").toString(), QString("application/octet-stream"));
            QCOMPARE(defaultCalls.last().toString(), QString("application/octet-stream"));
        }

        // 6. Updating backend.details while the menu is closed does not re-evaluate
        //    appsFor() or defaultAppName().
        {
            const QVariantMap laterDetails{{"path", "/tmp/unknown"}, {"mime", "text/plain"}};
            QVariant out;
            QMetaObject::invokeMethod(window.get(), "updateDetailsWhileClosed", Q_RETURN_ARG(QVariant, out),
                                      Q_ARG(QVariant, laterDetails));
            const QVariantMap res = out.toMap();
            QCOMPARE(res.value("appsForCount").toInt(), 0);
            QCOMPARE(res.value("defaultAppCount").toInt(), 0);
        }
    }

    void togglingListExpandArrowFocusesList()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("sub"));
        write(dir.filePath("sub/inner.txt"), "i");

        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("list"), QSize(1200, 640), 1, 400);
        QVERIFY(f.ready);

        QQuickItem *rightList = nullptr;
        QTRY_VERIFY((rightList = findVisibleItem(f.rightPane, [&](QQuickItem *item) {
            return item->property("model").value<QObject *>() == f.rightBackend->folder();
        })) != nullptr);
        QTRY_VERIFY(rightList->width() >= 300);

        const auto findArrow = [&](const QString &itemPath) -> QQuickItem * {
            QQuickItem *row = findVisibleItem(rightList, [&](QQuickItem *item) {
                return item->property("path").toString() == itemPath && item->property("tree").toBool();
            });
            return row ? findVisibleItem(row, [](QQuickItem *item) {
                return item->property("name").toString() == "forward";
            }) : nullptr;
        };

        // 1. Expanding a folder in the inactive split pane focuses its list and switches activePane.
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.leftPane);
        QTRY_VERIFY(f.leftPane->hasActiveFocus());
        QVERIFY(!rightList->hasActiveFocus());

        QQuickItem *arrow = nullptr;
        QTRY_VERIFY((arrow = findArrow(dir.filePath("sub"))) != nullptr);
        QTRY_VERIFY(arrow->width() > 0 && arrow->height() > 0);
        f.clickInPane(f.rightPane, arrow);
        QTRY_COMPARE(f.rightBackend->folder()->count(), 2);
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.rightPane);
        QTRY_VERIFY(rightList->hasActiveFocus());
        QTRY_VERIFY(f.rightPane->property("fileKeys").toBool());

        // 2. Collapsing a folder while focus is in the sidebar returns focus to the list.
        QMetaObject::invokeMethod(f.sidebar, "focusSidebar");
        QTRY_VERIFY(f.sidebar->hasActiveFocus());
        QVERIFY(!rightList->hasActiveFocus());

        QTRY_VERIFY((arrow = findArrow(dir.filePath("sub"))) != nullptr);
        f.clickInPane(f.rightPane, arrow);
        QTRY_COMPARE(f.rightBackend->folder()->count(), 1);
        QTRY_VERIFY(!f.sidebar->hasActiveFocus());
        QTRY_VERIFY(rightList->hasActiveFocus());
        QTRY_VERIFY(f.rightPane->property("fileKeys").toBool());
    }

    void helpOverlayListsHomeEndAndAltD()
    {
        QTemporaryDir dir;
        Theme theme(dir.filePath("theme"));
        QmlTestHost host(nullptr, false);
        host.setContextProperty("theme", &theme);
        QVERIFY2(host.loadUrl(QUrl("qrc:/FolioUI/HelpOverlay.qml")), qPrintable(host.lastError));
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join('\n')));

        const QVariantList groups = host.root->property("groups").toList();
        bool foundHomeEnd = false;
        bool foundAltD = false;
        bool foundSortOrder = false;
        bool foundFoldersFirst = false;
        for (const QVariant &entry : groups) {
            const QVariantMap group = entry.toMap();
            const QString title = group.value("title").toString();
            for (const QVariant &rowVar : group.value("shortcuts").toList()) {
                const QVariantList row = rowVar.toList();
                const QString label = row.value(0).toString();
                const QVariantList ways = row.value(1).toList();
                if (title == QStringLiteral("Moving around") && label == QStringLiteral("First or last item")) {
                    const QVariantList expected{QVariantList{"Home"}, QVariantList{"End"}};
                    QCOMPARE(ways, expected);
                    foundHomeEnd = true;
                } else if (title == QStringLiteral("Moving around") && label == QStringLiteral("Type a path or a server's address")) {
                    const QVariantList expected{QVariantList{"Ctrl", "L"}, QVariantList{"Alt", "D"}};
                    QCOMPARE(ways, expected);
                    foundAltD = true;
                } else if (title == QStringLiteral("View") && label == QStringLiteral("Next or previous sort order")) {
                    const QVariantList expected{QVariantList{"Ctrl", "S"}, QVariantList{"Ctrl", "Shift", "S"}};
                    QCOMPARE(ways, expected);
                    foundSortOrder = true;
                } else if (title == QStringLiteral("View") && label == QStringLiteral("Folders first")) {
                    const QVariantList expected{QVariantList{"Ctrl", "Alt", "S"}};
                    QCOMPARE(ways, expected);
                    foundFoldersFirst = true;
                }
            }
        }
        QVERIFY(foundHomeEnd);
        QVERIFY(foundAltD);
        QVERIFY(foundSortOrder);
        QVERIFY(foundFoldersFirst);
    }

    void folioCheckBoxAndCheckedMenuItemsWorkConsistently()
    {
        QTemporaryDir home;
        auto fake = fakeDisks();
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        QStringList problems;
        QObject::connect(&engine, &QQmlEngine::warnings, [&](const QList<QQmlError> &warnings) {
            for (const QQmlError &warning : warnings)
                problems << warning.toString();
        });

        // 1. Shared FolioCheckBox toggles on click, Return, and Enter, showing its check glyph only when checked.
        QQmlComponent boxComp(&engine);
        boxComp.setData(R"qml(
            import QtQuick
            Window {
                width: 400; height: 120; visible: true
                FolioCheckBox {
                    id: box
                    objectName: "box"
                    anchors.centerIn: parent
                    text: "Remember this choice"
                }
            }
        )qml", QUrl("qrc:/FolioUI/FolioCheckBoxTest.qml"));
        std::unique_ptr<QObject> boxRoot(boxComp.create());
        QVERIFY2(boxRoot, qPrintable(boxComp.errorString()));
        auto *boxWindow = qobject_cast<QQuickWindow *>(boxRoot.get());
        QVERIFY(boxWindow);
        QVERIFY(QTest::qWaitForWindowExposed(boxWindow));
        boxWindow->requestActivate();
        QVERIFY(QTest::qWaitForWindowFocused(boxWindow));
        auto *box = boxWindow->findChild<QQuickItem *>("box");
        QVERIFY(box);
        QVERIFY(box->property("checkable").toBool());
        QVERIFY(!box->property("checked").toBool());

        const auto findCheckGlyph = [&]() -> QQuickItem * {
            for (QQuickItem *child : box->findChildren<QQuickItem *>()) {
                if (child->property("name").toString() == QStringLiteral("check"))
                    return child;
            }
            return nullptr;
        };
        QQuickItem *glyph = findCheckGlyph();
        QVERIFY(glyph);
        QVERIFY(!glyph->isVisible());

        box->forceActiveFocus();
        QTest::keyClick(boxWindow, Qt::Key_Return);
        QTRY_VERIFY(box->property("checked").toBool());
        QVERIFY(glyph->isVisible());
        QTest::keyClick(boxWindow, Qt::Key_Enter);
        QTRY_VERIFY(!box->property("checked").toBool());
        QVERIFY(!glyph->isVisible());
        boxWindow->close();

        // 2. FormatDialog's filesystem menu uses FolioMenuItem.checked (never keys: "✓").
        QQmlComponent fmtComp(&engine);
        fmtComp.setData(R"qml(
            import QtQuick
            Window {
                width: 800; height: 600; visible: true
                FormatDialog { id: dialog; anchors.fill: parent }
                function openAndInspect() {
                    dialog.open({ id: "stick", label: "Photos", title: "SanDisk Ultra" })
                    const findMenu = item => {
                        for (const child of item.resources) {
                            if (child && typeof child.itemAt === "function" && child.count > 0)
                                return child
                        }
                        for (const child of item.children) {
                            const found = findMenu(child)
                            if (found) return found
                        }
                        return null
                    }
                    const menu = findMenu(dialog)
                    const snapshot = () => {
                        const out = []
                        for (let i = 0; i < menu.count; ++i) {
                            const entry = menu.itemAt(i)
                            out.push({ text: entry.text, checked: entry.checked, keys: entry.keys })
                        }
                        return out
                    }
                    const before = snapshot()
                    menu.itemAt(1).triggered()
                    const after = snapshot()
                    return { before: before, after: after, choice: dialog.choice }
                }
            }
        )qml", QUrl("qrc:/FolioUI/FormatDialogCheckedTest.qml"));
        std::unique_ptr<QObject> fmtRoot(fmtComp.create());
        QVERIFY2(fmtRoot, qPrintable(fmtComp.errorString()));
        QVariant resultVar;
        QMetaObject::invokeMethod(fmtRoot.get(), "openAndInspect", Q_RETURN_ARG(QVariant, resultVar));
        const QVariantMap result = resultVar.toMap();
        const QVariantList before = result.value("before").toList();
        const QVariantList after = result.value("after").toList();
        QVERIFY(before.size() >= 2);
        QVERIFY(before.at(0).toMap().value("checked").toBool());
        QVERIFY(!before.at(1).toMap().value("checked").toBool());
        for (const QVariant &item : before)
            QCOMPARE(item.toMap().value("keys").toString(), QString());
        QCOMPARE(result.value("choice").toInt(), 1);
        QVERIFY(!after.at(0).toMap().value("checked").toBool());
        QVERIFY(after.at(1).toMap().value("checked").toBool());
        for (const QVariant &item : after)
            QCOMPARE(item.toMap().value("keys").toString(), QString());

        // 3. PreviewPane's "Opens with" menu uses FolioMenuItem.checked (never keys: "✓").
        Backend backend(home.path());
        Places places(home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("chooser", false);
        engine.rootContext()->setContextProperty("translator", QVariantMap{{"language", "en"}, {"dateLocale", "en_US"}});
        QQmlComponent paneComp(&engine);
        paneComp.setData(R"qml(
            import QtQuick
            Window {
                width: 600; height: 600; visible: true
                QtObject {
                    id: stubOps
                    signal modesChanged(var paths)
                    property var store: ({ pickedId: "app-a" })
                    function appsFor() {
                        return [
                            { id: "app-a", name: "App A", isDefault: store.pickedId === "app-a" },
                            { id: "app-b", name: "App B", isDefault: store.pickedId === "app-b" }
                        ]
                    }
                    function defaultAppName() { return store.pickedId === "app-a" ? "App A" : "App B" }
                    function setDefaultApp(path, id) { store.pickedId = id }
                }
                QtObject {
                    id: stubFolderPane
                    property var current: ({ path: "/tmp/note.txt", name: "note.txt", kind: "text", mime: "text/plain", isDir: false, size: 12 })
                    property bool inTrash: false
                    property int currentIndex: 0
                    property var paneBackend: backend
                    property var paneFileOps: stubOps
                }
                PreviewPane {
                    id: previewPane
                    anchors.fill: parent
                    folderPane: stubFolderPane
                }
                function inspectAppsMenu() {
                    const findMenu = item => {
                        for (const child of item.resources) {
                            if (child && typeof child.itemAt === "function" && child.count > 0)
                                return child
                        }
                        for (const child of item.children) {
                            const found = findMenu(child)
                            if (found) return found
                        }
                        return null
                    }
                    const menu = findMenu(previewPane)
                    const snapshot = () => {
                        const out = []
                        for (let i = 0; i < menu.count; ++i) {
                            const entry = menu.itemAt(i)
                            out.push({ text: entry.text, checked: entry.checked, keys: entry.keys })
                        }
                        return out
                    }
                    const before = snapshot()
                    menu.itemAt(1).triggered()
                    const after = snapshot()
                    return { before: before, after: after }
                }
            }
        )qml", QUrl("qrc:/FolioUI/PreviewPaneCheckedTest.qml"));
        std::unique_ptr<QObject> paneRoot(paneComp.create());
        QVERIFY2(paneRoot, qPrintable(paneComp.errorString()));
        QVariant paneResVar;
        QMetaObject::invokeMethod(paneRoot.get(), "inspectAppsMenu", Q_RETURN_ARG(QVariant, paneResVar));
        const QVariantMap paneRes = paneResVar.toMap();
        const QVariantList paneBefore = paneRes.value("before").toList();
        const QVariantList paneAfter = paneRes.value("after").toList();
        QCOMPARE(paneBefore.size(), 2);
        QVERIFY(paneBefore.at(0).toMap().value("checked").toBool());
        QVERIFY(!paneBefore.at(1).toMap().value("checked").toBool());
        for (const QVariant &item : paneBefore)
            QCOMPARE(item.toMap().value("keys").toString(), QString());
        QCOMPARE(paneAfter.size(), 2);
        QVERIFY(!paneAfter.at(0).toMap().value("checked").toBool());
        QVERIFY(paneAfter.at(1).toMap().value("checked").toBool());
        for (const QVariant &item : paneAfter)
            QCOMPARE(item.toMap().value("keys").toString(), QString());
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    // Q5: FileMenu opened via Shift+F10 waits for Shift release before switching Trash to Delete…,
    // matching PlaceMenu, while Shift+right-click switches to Delete… immediately.
    void fileMenuShiftF10WaitsForShiftRelease()
    {
        QTemporaryDir home, pluginsDir;
        QVERIFY(QDir(home.path()).mkdir("files"));
        write(home.filePath("files/alpha.txt"), "a");
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps realFileOps;
        Plugins bundled("en", {pluginsDir.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QmlTestHost host(&thumbnails, false);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("chooser", static_cast<QObject *>(nullptr));
        host.setContextProperty("theme", &theme);
        host.setContextProperty("realFileOps", &realFileOps);
        host.setContextProperty("plugins", &bundled);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("places", &places);

        QVERIFY2(host.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                id: win
                width: 900; height: 620; visible: true
                property bool shiftDown: false
                property string viewMode: "list"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                property QtObject fileOps: QtObject {
                    signal renamed(string from, string to)
                    signal done(string folder, string name)
                    signal failed(string message)
                    signal asked()
                    signal notice(string notice)
                    signal activateRequested()
                    signal releasing(string root)
                    signal drivesChanged()
                    property string busy: ""
                    property var clash: ({})
                    property bool canPaste: false
                    property string undoName: ""
                    function shiftHeld() { return win.shiftDown }
                    function inTrash(p) { return realFileOps.inTrash(p) }
                    function appsFor(p, m) { return realFileOps.appsFor(p, m) }
                    function canExtract(ps) { return realFileOps.canExtract(ps) }
                    function canBurn(p) { return realFileOps.canBurn(p) }
                    function burnTargets(p) { return realFileOps.burnTargets(p) }
                    function canSetExecutable(ps) { return realFileOps.canSetExecutable(ps) }
                    function executable(ps) { return realFileOps.executable(ps) }
                    function defaultAppName(m) { return realFileOps.defaultAppName(m) }
                }
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/FileMenuShiftF10Test.qml"), true),
                 qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);
        auto *pane = host.root->property("paneItem").value<QObject *>();
        QVERIFY(pane);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));

        backend.navigate(home.filePath("files"));
        QTRY_COMPARE(backend.folder()->count(), 1);
        const QString alpha = home.filePath("files/alpha.txt");
        QTRY_COMPARE(pane->property("current").toMap().value("path").toString(), alpha);

        const auto findMenu = [&]() -> QObject * {
            for (QObject *child : pane->findChildren<QObject *>())
                if (child->metaObject()->indexOfProperty("forSelection") >= 0)
                    return child;
            return nullptr;
        };
        const auto lastItem = [&](QObject *menu) -> QQuickItem * {
            QQuickItem *item = nullptr;
            const int idx = menu->property("count").toInt() - 1;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, idx));
            return item;
        };

        // 1. Shift+F10 while Shift is held must keep "Trash" until Shift is released and pressed again.
        window->setProperty("shiftDown", true);
        QTest::keyClick(window, Qt::Key_F10, Qt::ShiftModifier);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = findMenu()) && menu->property("visible").toBool());
        QCOMPARE(menu->property("waitingForShiftRelease").toBool(), true);
        QCOMPARE(menu->property("shifted").toBool(), false);
        QCOMPARE(lastItem(menu)->property("text").toString(), QStringLiteral("Trash"));

        // Holding Shift past the 50ms poll interval must still keep "Trash".
        QTest::qWait(120);
        QCOMPARE(menu->property("waitingForShiftRelease").toBool(), true);
        QCOMPARE(menu->property("shifted").toBool(), false);
        QCOMPARE(lastItem(menu)->property("text").toString(), QStringLiteral("Trash"));

        // Releasing Shift clears the guard while staying "Trash".
        window->setProperty("shiftDown", false);
        QTRY_COMPARE(menu->property("waitingForShiftRelease").toBool(), false);
        QCOMPARE(lastItem(menu)->property("text").toString(), QStringLiteral("Trash"));

        // Pressing Shift again switches to "Delete…".
        window->setProperty("shiftDown", true);
        QTRY_COMPARE(lastItem(menu)->property("text").toString(), QStringLiteral("Delete…"));
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());

        // 2. Opening directly (as Shift+right-click does) while Shift is held shows "Delete…" right away.
        const QVariantMap itemMap{{"path", alpha}, {"name", "alpha.txt"}, {"isDir", false}};
        QVERIFY(QMetaObject::invokeMethod(pane, "showFileMenu",
                                          Q_ARG(QVariant, itemMap),
                                          Q_ARG(QVariant, home.filePath("files")),
                                          Q_ARG(QVariant, QVariant::fromValue<QObject *>(nullptr)),
                                          Q_ARG(QVariant, QPointF(20, 20)),
                                          Q_ARG(QVariant, false)));
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("waitingForShiftRelease").toBool(), false);
        QCOMPARE(menu->property("shifted").toBool(), true);
        QCOMPARE(lastItem(menu)->property("text").toString(), QStringLiteral("Delete…"));
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    }

    // Q5: Triggering a plugin target submenu item in either main or Share invokes backend.perform.
    void fileMenuTriggersPluginTargetSubmenus()
    {
        QTemporaryDir home;
        const QString file = home.filePath("notes.txt");
        write(file, "x");
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        Translator translator(home.filePath("language"), home.path());
        QmlTestHost host(nullptr, false);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("places", &places);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("chooser", static_cast<QObject *>(nullptr));

        QVERIFY2(host.loadData(R"(
            import QtQuick
            Window {
                id: win
                width: 480; height: 360; visible: true
                property var performed: []
                property QtObject backend: QtObject {
                    property string path: ""
                    property var details: ({})
                    property var folder: ({ selectedCount: 0 })
                    function perform(plugin, id, paths, target) {
                        win.performed = win.performed.concat([[plugin, id, paths, target]])
                    }
                }
                property QtObject fileOps: QtObject {
                    property string undoName: ""
                    property bool canPaste: false
                    function inTrash(p) { return false }
                    function appsFor(p, m) { return [] }
                    function canExtract(ps) { return false }
                    function canBurn(p) { return false }
                    function burnTargets(p) { return [] }
                    function canSetExecutable(ps) { return false }
                    function executable(ps) { return false }
                    function defaultAppName(m) { return "" }
                    function shiftHeld() { return false }
                }
                property QtObject plugins: QtObject {
                    function actionsFor(ps) {
                        return [
                            {
                                plugin: "hosts",
                                id: "copy",
                                menu: "main",
                                label: "Copy To",
                                targets: [{ id: "nas", name: "NAS" }]
                            },
                            {
                                plugin: "drop",
                                id: "send",
                                menu: "share",
                                label: "Send To",
                                targets: [{ id: "phone", name: "Phone" }]
                            }
                        ]
                    }
                }
                FileMenu { id: menu }
                function findSubMenu(parentMenu, title) {
                    for (let i = 0; i < parentMenu.count; ++i) {
                        const entry = parentMenu.itemAt(i)
                        if (entry && entry.subMenu && entry.subMenu.title === title)
                            return entry.subMenu
                    }
                    return null
                }
                function triggerTargets(path, folder) {
                    menu.show({ path: path, name: "notes.txt", isDir: false, mime: "text/plain" }, folder)
                    const copyMenu = findSubMenu(menu, "Copy To")
                    if (copyMenu && copyMenu.count > 0)
                        copyMenu.itemAt(0).triggered()
                    const share = findSubMenu(menu, "Share")
                    const sendMenu = share ? findSubMenu(share, "Send To") : null
                    if (sendMenu && sendMenu.count > 0)
                        sendMenu.itemAt(0).triggered()
                    menu.close()
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/FileMenuPluginTargetsTest.qml")),
                 qPrintable(host.lastError));

        QVERIFY(QMetaObject::invokeMethod(host.root.get(), "triggerTargets",
                                          Q_ARG(QVariant, file), Q_ARG(QVariant, home.path())));
        const QVariantList performed = host.root->property("performed").toList();
        QCOMPARE(performed.size(), 2);
        QCOMPARE(performed.at(0).toList(), QVariantList({"hosts", "copy", QVariantList({file}), "nas"}));
        QCOMPARE(performed.at(1).toList(), QVariantList({"drop", "send", QVariantList({file}), "phone"}));
    }

    void windowsDestroysPendingAndOpenWindowsOnTeardown()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        write(dir.filePath("a.txt"), "x");

        Translator translator(dir.filePath("language"), dir.path());
        Theme theme(dir.filePath("theme"));
        Places places(dir.path());
        Thumbnails thumbnails(dir.filePath("cache"));
        Plugins plugins(QStringLiteral("en"), {}, dir.filePath("folio.conf"));
        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.addImageProvider("plugin-icon", new PluginIconProvider);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("plugins", &plugins);

        QPointer<QQuickWindow> closedWindow;
        QPointer<QObject> closedSplit;
        QPointer<QQuickWindow> openWindow;
        QPointer<QObject> openSplit;
        {
            Windows windows(&engine, &plugins, &places);
            const QWindowList beforeFirst = QGuiApplication::topLevelWindows();
            QVERIFY(windows.open(dir.path()));
            for (QWindow *w : QGuiApplication::topLevelWindows())
                if (!beforeFirst.contains(w))
                    closedWindow = qobject_cast<QQuickWindow *>(w);
            QVERIFY(closedWindow);
            closedSplit = windows.openSplit(closedWindow, dir.path());
            QVERIFY(closedSplit);

            const QWindowList beforeSecond = QGuiApplication::topLevelWindows();
            QVERIFY(windows.open(dir.path()));
            for (QWindow *w : QGuiApplication::topLevelWindows())
                if (!beforeSecond.contains(w))
                    openWindow = qobject_cast<QQuickWindow *>(w);
            QVERIFY(openWindow);
            openSplit = windows.openSplit(openWindow, dir.path());
            QVERIFY(openSplit);

            // Close the first window without flushing DeferredDelete, and leave
            // the second window open; ~Windows() must destroy all four panes
            // before QQmlEngine unwinds.
            closedWindow->close();
            QVERIFY(closedWindow);
        }
        QVERIFY(!closedWindow);
        QVERIFY(!closedSplit);
        QVERIFY(!openWindow);
        QVERIFY(!openSplit);
    }

    void qSettingsPathIsIsolatedPerSlot()
    {
        const QString firstPath = QSettings().fileName();
        QVERIFY2(firstPath.startsWith(slotConfig->path() + '/'), qPrintable(firstPath));
        {
            QSettings first;
            first.setValue("viewMode", QStringLiteral("grid"));
            first.sync();
        }
        QCOMPARE(QSettings().value("viewMode").toString(), QStringLiteral("grid"));

        cleanup();
        init();

        QSettings second;
        const QString secondPath = second.fileName();
        QVERIFY2(secondPath.startsWith(slotConfig->path() + '/'), qPrintable(secondPath));
        QVERIFY2(secondPath != firstPath, qPrintable(secondPath));
        QVERIFY(!second.contains("viewMode"));
    }

    void columnsRevealEndUnderClampedContentWidth_data()
    {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("ltr") << false;
        QTest::newRow("rtl") << true;
    }

    void columnsRevealEndUnderClampedContentWidth()
    {
        QFETCH(bool, mirrored);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString deep = home.filePath("a/b/c");
        QVERIFY(QDir().mkpath(deep + "/sub"));
        write(deep + "/sub/leaf.txt", "x");

        Backend backend(home.path());
        Places places(home.path());
        backend.setPlaces(&places);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                property bool mirrored
                width: 783; height: 480; visible: true
                property alias cursor: columns.currentIndex
                Item {
                    anchors.fill: parent
                    LayoutMirroring.enabled: mirrored
                    LayoutMirroring.childrenInherit: true
                    FolderColumns { id: columns; objectName: "columns"; anchors.fill: parent }
                }
                function flick() {
                    return Array.from(columns.children).find(c => c.contentX !== undefined)
                }
                function startAt(path) { columns.startAt(path) }
                function scrollOldest() {
                    const f = flick()
                    f.contentX = mirrored ? f.contentWidth - f.width : 0
                }
                function contentX() { return flick().contentX }
                function contentWidth() { return flick().contentWidth }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsClampedRevealTest.qml"));
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{"mirrored", mirrored}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        const auto readReal = [&](const char *fn) {
            QVariant v;
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, v));
            return v.toReal();
        };

        // Pick home/a/b/c so hidden = 3 (hiddenWidth = 783) and flick.contentWidth
        // is clamped at hiddenWidth + width = 1566.
        QMetaObject::invokeMethod(root.get(), "startAt", Q_ARG(QVariant, deep));
        backend.navigate(deep);
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        const qreal clampedWidth = 3 * 261.0 + 783.0;
        const qreal revealedX = mirrored ? 0.0 : 3 * 261.0;
        QTRY_COMPARE(readReal("contentWidth"), clampedWidth);
        QTRY_COMPARE(readReal("contentX"), revealedX);

        // Scroll back to the oldest ancestor, then select `sub` so `inside`
        // appears while flick.contentWidth stays clamped at 1566.
        QMetaObject::invokeMethod(root.get(), "scrollOldest");
        QTRY_COMPARE(readReal("contentX"), mirrored ? 3 * 261.0 : 0.0);
        root->setProperty("cursor", 0);
        QCOMPARE(readReal("contentWidth"), clampedWidth);
        QTRY_COMPARE(readReal("contentX"), revealedX);

        // Scroll oldest again, then verify a breadcrumb-only refresh (e.g. from
        // Places::changed on a drive rename/mount update) preserves contentX
        // instead of snapping back to the newest column.
        QMetaObject::invokeMethod(root.get(), "scrollOldest");
        const qreal oldestX = mirrored ? 3 * 261.0 : 0.0;
        QTRY_COMPARE(readReal("contentX"), oldestX);
        emit places.changed();
        QCoreApplication::processEvents();
        QCOMPARE(readReal("contentX"), oldestX);

        // Navigating into `sub` (still within the clamped contentWidth) does
        // call revealEnd() and brings `here` back into view.
        backend.navigate(deep + "/sub");
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        QTRY_COMPARE(readReal("contentWidth"), clampedWidth);
        QTRY_COMPARE(readReal("contentX"), revealedX);
    }

    void folderDropClearsHighlightOverRefusingSubfolderAndGuardsNullItems()
    {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QVERIFY(QDir(home.path()).mkpath("project/install"));
        QVERIFY(QDir(home.path()).mkpath("other"));

        FileOps ops;
        const std::unique_ptr<QQmlPropertyMap> theme(QQmlPropertyMap::create());
        theme->insert("accent", QColor(Qt::blue));
        theme->insert("radius", 0);
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("fileOps", &ops);
        engine.rootContext()->setContextProperty("theme", theme.get());
        engine.rootContext()->setContextProperty("home", home.path());

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                width: 200; height: 200; visible: true
                property bool detachItems: false
                property bool otherContains: false
                FolderDrop {
                    id: dropArea; objectName: "dropArea"
                    anchors.fill: parent; z: -1
                    folder: home
                    items: detachItems ? null : list
                }
                ListView {
                    id: list; anchors.fill: parent; model: ["project", "other"]
                    delegate: DropArea {
                        required property string modelData
                        readonly property bool isDir: true
                        width: 200; height: 40
                        onEntered: (drag) => { drag.accepted = fileOps.canDrop(drag.urls, home + '/' + modelData) }
                        onContainsDragChanged: if (modelData === "other") otherContains = containsDrag
                    }
                }
            }
        )", QUrl::fromLocalFile(QFINDTESTDATA("../src/FolderDrop.qml") + ".highlight.test.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *dropArea = window->findChild<QQuickItem *>("dropArea");
        QVERIFY(dropArea);
        QVERIFY(!dropArea->childItems().isEmpty());
        QQuickItem *highlight = dropArea->childItems().first();
        QVERIFY(!highlight->isVisible());

        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(home.filePath("project/install"))});

        // 1. Entering empty space lights up the backdrop highlight.
        QDragEnterEvent enterEmpty(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterEmpty);
        QVERIFY(enterEmpty.isAccepted());
        QVERIFY(highlight->isVisible());

        // 2. Moving onto the refusing subfolder rejects the move (forbidden cursor)
        // and clears the backdrop highlight.
        QDragMoveEvent moveOverRefusing(QPointF(100, 20), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &moveOverRefusing);
        QVERIFY(!moveOverRefusing.isAccepted());
        QVERIFY(!highlight->isVisible());

        // 3. Moving onto an accepting subfolder activates that subfolder while keeping backdrop unlit.
        QDragMoveEvent moveOverAccepting(QPointF(100, 60), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &moveOverAccepting);
        QVERIFY(moveOverAccepting.isAccepted());
        QVERIFY(root->property("otherContains").toBool());
        QVERIFY(!highlight->isVisible());

        // 4. Moving back to empty space restores drag acceptance and the backdrop highlight.
        QDragMoveEvent moveBackEmpty(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &moveBackEmpty);
        QVERIFY(moveBackEmpty.isAccepted());
        QVERIFY(!root->property("otherContains").toBool());
        QVERIFY(highlight->isVisible());

        QDragLeaveEvent leave;
        QGuiApplication::sendEvent(window, &leave);
        QVERIFY(!highlight->isVisible());

        // 5. Entering directly over the refusing subfolder rejects (forbidden cursor),
        // and moving off it onto empty space then accepts and lights up the backdrop.
        QDragEnterEvent enterRefusing(QPointF(100, 20), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterRefusing);
        QVERIFY(!enterRefusing.isAccepted());
        QVERIFY(!highlight->isVisible());

        QDragMoveEvent moveToEmpty(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &moveToEmpty);
        QVERIFY(moveToEmpty.isAccepted());
        QVERIFY(highlight->isVisible());

        QDragLeaveEvent leave2;
        QGuiApplication::sendEvent(window, &leave2);
        QVERIFY(!highlight->isVisible());

        // 6. Null `items` (e.g. while a Loader is switching views) safely rejects without error.
        root->setProperty("detachItems", true);
        QDragEnterEvent enterDetached(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterDetached);
        QVERIFY(!enterDetached.isAccepted());
        QVERIFY(!highlight->isVisible());
        QDropEvent dropDetached(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &dropDetached);
        QVERIFY(!dropDetached.isAccepted());

        // 6. Dropping with CopyAction | LinkAction (FileDrag's actions) accepts a supported action.
        root->setProperty("detachItems", false);
        QSignalSpy done(&ops, &FileOps::done);
        QDragEnterEvent enterCopy(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enterCopy);
        QVERIFY(enterCopy.isAccepted());
        QDropEvent dropCopy(QPointF(100, 150), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &dropCopy);
        QVERIFY(dropCopy.isAccepted());
        QCOMPARE(dropCopy.dropAction(), Qt::CopyAction);
        QVERIFY(done.wait(3000));
        QVERIFY(QFileInfo(home.filePath("install")).isDir());
    }

    void fileTileZoomDragHotspotAndDropAction()
    {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QVERIFY(QDir(home.path()).mkpath("target"));
        write(home.filePath("notes.txt"), "hello");

        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), sourceFolder() + "/i18n");
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});

        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("targetPath", home.filePath("target"));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        // 1. FileDrag keeps CopyAction | LinkAction without MoveAction so
        // external drops out of Folio never default to moving files.
        QQmlComponent dragComp(&engine);
        dragComp.setData("import QtQuick\nFileDrag { readonly property int actions: Drag.supportedActions }\n",
                         QUrl::fromLocalFile(sourceFolder() + "/FileDragActionsTest.qml"));
        std::unique_ptr<QObject> fileDrag(dragComp.create());
        QVERIFY2(fileDrag, qPrintable(dragComp.errorString()));
        QCOMPARE(fileDrag->property("actions").toInt(), int(Qt::CopyAction | Qt::LinkAction));

        // 2. FileTile captures the zoomed artBox and centers the drag hotSpot
        // on the captured image rather than using tile.width / 2.
        QQmlComponent tileComp(&engine);
        tileComp.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 480; height: 360; visible: true
                property alias tileZoom: entry.zoom
                property point startedHotSpot: Qt.point(-1, -1)
                property int starts: 0
                property var drags: QtObject {
                    function startItem(path, selected, picture, hotSpot, folder) {
                        win.startedHotSpot = hotSpot
                        win.starts += 1
                    }
                }
                FileTile {
                    id: entry; objectName: "entry"
                    x: 20; y: 20; width: 320; height: 300
                    zoom: 1
                    index: 0; name: "target"; path: targetPath; isDir: true
                    kind: "folder"; mime: "inode/directory"; extension: ""
                    size: 0; modified: new Date(0); itemCount: 0; icon: ""; selected: false
                }
                Image { id: probe; objectName: "probe"; source: entry.dragImage; visible: false }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/TileZoomDragTest.qml"));
        std::unique_ptr<QObject> root(tileComp.create());
        QVERIFY2(root, qPrintable(tileComp.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *entry = window->findChild<QQuickItem *>("entry");
        auto *probe = window->findChild<QQuickItem *>("probe");
        QVERIFY(entry && probe);

        const auto triggerDrag = [&] {
            const int before = root->property("starts").toInt();
            const QPoint startPt = entry->mapToScene(QPointF(160, 80)).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, startPt);
            QTest::mouseMove(window, startPt + QPoint(30, 0));
            QTest::mouseMove(window, startPt + QPoint(60, 0));
            QTRY_VERIFY(root->property("starts").toInt() > before);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, startPt + QPoint(60, 0));
        };

        const qreal dpr = window->devicePixelRatio();

        // Zoom 1x on a 320px wide tile: captured image is 128x92 (scaled by DPR) and hotspot is (64, 46).
        QTest::mouseMove(window, QPoint(460, 340));
        QTest::mouseMove(window, entry->mapToScene(QPointF(160, 80)).toPoint());
        QTRY_VERIFY(!entry->property("dragImage").toUrl().isEmpty());
        QTRY_COMPARE(probe->implicitWidth(), qreal(qRound(128.0 * dpr)));
        QTRY_COMPARE(probe->implicitHeight(), qreal(qRound(92.0 * dpr)));
        triggerDrag();
        QCOMPARE(root->property("startedHotSpot").toPointF(), QPointF(64.0, 46.0));

        // Zoom 2x while hovered: drag picture recaptures at 256x184 (scaled by DPR) and hotspot tracks to (128, 92).
        root->setProperty("tileZoom", 2.0);
        QTRY_VERIFY(!entry->property("dragImage").toUrl().isEmpty());
        QTRY_COMPARE(probe->implicitWidth(), qreal(qRound(256.0 * dpr)));
        QTRY_COMPARE(probe->implicitHeight(), qreal(qRound(184.0 * dpr)));
        triggerDrag();
        QCOMPARE(root->property("startedHotSpot").toPointF(), QPointF(128.0, 92.0));

        // 3. Dropping onto a folder FileTile with CopyAction | LinkAction accepts CopyAction.
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(home.filePath("notes.txt"))});
        const QPointF dropPt = entry->mapToScene(QPointF(160, 80));
        QSignalSpy done(&fileOps, &FileOps::done);
        QDragEnterEvent enter(dropPt, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(dropPt, Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(drop.dropAction(), Qt::CopyAction);
        QVERIFY(done.wait(3000));
        QVERIFY(QFileInfo::exists(home.filePath("target/notes.txt")));
    }

    void kineticScrollNestedScrollEndReachesOuterFlickable()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                width: 300; height: 200; visible: true
                Flickable {
                    id: outer
                    objectName: "outer"
                    anchors.fill: parent
                    contentWidth: 2000
                    contentHeight: height
                    boundsBehavior: Flickable.StopAtBounds
                    flickDeceleration: 1800
                    maximumFlickVelocity: 5000
                    KineticScroll { target: outer; horizontal: true }
                    Flickable {
                        id: inner
                        objectName: "inner"
                        width: 2000; height: parent.height
                        contentWidth: width
                        contentHeight: 2000
                        boundsBehavior: Flickable.StopAtBounds
                        flickDeceleration: 1800
                        maximumFlickVelocity: 5000
                        KineticScroll { target: inner }
                    }
                }
            }
        )", QUrl("file:///NestedKineticScrollTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *outer = window->findChild<QQuickItem *>("outer");
        auto *inner = window->findChild<QQuickItem *>("inner");
        QVERIFY(outer && inner);

        const QPointF center(150, 100);
        const QPointingDevice *pad = QPointingDevice::primaryPointingDevice();
        const auto sendWheel = [&](QPoint pixelDelta, QPoint angleDelta, Qt::ScrollPhase phase, quint64 ts) {
            QWheelEvent ev(center, window->mapToGlobal(center), pixelDelta, angleDelta,
                           Qt::NoButton, Qt::NoModifier, phase, false, Qt::MouseEventNotSynthesized, pad);
            ev.setTimestamp(ts);
            QCoreApplication::sendEvent(window, &ev);
        };

        // 1) Interleaved/diagonal gesture where both inner (vertical) and outer (horizontal)
        // collect velocity: inner flicking on ScrollEnd must not swallow ScrollEnd from outer.
        outer->setProperty("contentX", 500);
        inner->setProperty("contentY", 500);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollBegin, 100);
        sendWheel(QPoint(0, -30), QPoint(0, -30), Qt::ScrollUpdate, 110);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollUpdate, 120);
        sendWheel(QPoint(0, -30), QPoint(0, -30), Qt::ScrollUpdate, 130);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollUpdate, 140);
        const qreal beforeOuterX = outer->property("contentX").toReal();
        const qreal beforeInnerY = inner->property("contentY").toReal();
        sendWheel(QPoint(0, 0), QPoint(0, 0), Qt::ScrollEnd, 148);
        QTRY_VERIFY(inner->property("contentY").toReal() > beforeInnerY + 50);
        QTRY_VERIFY(outer->property("contentX").toReal() > beforeOuterX + 50);

        // 2) Slow vertical jitter on inner (below flick threshold) + fast horizontal swipe on outer:
        // ScrollEnd must still reach outer so outer coasts.
        QMetaObject::invokeMethod(outer, "cancelFlick");
        QMetaObject::invokeMethod(inner, "cancelFlick");
        outer->setProperty("contentX", 500);
        inner->setProperty("contentY", 500);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollBegin, 300);
        sendWheel(QPoint(0, -1), QPoint(0, -1), Qt::ScrollUpdate, 310);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollUpdate, 320);
        sendWheel(QPoint(-30, 0), QPoint(-30, 0), Qt::ScrollUpdate, 336);
        const qreal beforeOuterX2 = outer->property("contentX").toReal();
        sendWheel(QPoint(0, 0), QPoint(0, 0), Qt::ScrollEnd, 344);
        QTRY_VERIFY(outer->property("contentX").toReal() > beforeOuterX2 + 50);

        // 3) Nested vertical-in-vertical when inner is already at its bottom edge:
        // ScrollEnd must not trigger a no-op flick on inner or swallow ScrollEnd from outer.
        QQmlComponent nestedVertical(&engine);
        nestedVertical.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                width: 300; height: 200; visible: true
                Flickable {
                    id: outerV
                    objectName: "outerV"
                    anchors.fill: parent
                    contentWidth: width
                    contentHeight: 2000
                    boundsBehavior: Flickable.StopAtBounds
                    flickDeceleration: 1800
                    maximumFlickVelocity: 5000
                    KineticScroll { target: outerV }
                    Flickable {
                        id: innerV
                        objectName: "innerV"
                        y: 500
                        width: parent.width; height: 200
                        contentWidth: width
                        contentHeight: 600
                        boundsBehavior: Flickable.StopAtBounds
                        flickDeceleration: 1800
                        maximumFlickVelocity: 5000
                        KineticScroll { target: innerV }
                    }
                }
            }
        )", QUrl("file:///NestedVerticalKineticScrollTest.qml"));
        QVERIFY2(nestedVertical.isReady(), qPrintable(nestedVertical.errorString()));
        std::unique_ptr<QObject> vRoot(nestedVertical.create());
        QVERIFY(vRoot);
        auto *vWindow = qobject_cast<QQuickWindow *>(vRoot.get());
        QVERIFY(vWindow);
        QVERIFY(QTest::qWaitForWindowExposed(vWindow));
        auto *outerV = vWindow->findChild<QQuickItem *>("outerV");
        auto *innerV = vWindow->findChild<QQuickItem *>("innerV");
        QVERIFY(outerV && innerV);
        outerV->setProperty("contentY", 500);
        innerV->setProperty("contentY", 400); // at bottom edge (600 - 200)
        const auto sendVWheel = [&](QPoint pixelDelta, Qt::ScrollPhase phase, quint64 ts) {
            QWheelEvent ev(center, vWindow->mapToGlobal(center), pixelDelta, pixelDelta,
                           Qt::NoButton, Qt::NoModifier, phase, false, Qt::MouseEventNotSynthesized, pad);
            ev.setTimestamp(ts);
            QCoreApplication::sendEvent(vWindow, &ev);
        };
        sendVWheel(QPoint(0, -30), Qt::ScrollBegin, 500);
        sendVWheel(QPoint(0, -30), Qt::ScrollUpdate, 516);
        sendVWheel(QPoint(0, -30), Qt::ScrollUpdate, 532);
        const qreal beforeOuterV = outerV->property("contentY").toReal();
        sendVWheel(QPoint(0, 0), Qt::ScrollEnd, 540);
        QTRY_VERIFY(outerV->property("contentY").toReal() > beforeOuterV + 50);
    }

    void viewButtonsCycleViewAndShortcuts()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("zdir"));
        write(dir.filePath("alpha.txt"), "hello world");
        write(dir.filePath("beta.log"), "log entry");
        write(dir.filePath(".secret.txt"), "hidden");

        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("columns"), QSize(1200, 680), 3);
        QVERIFY(f.ready);

        QQuickItem *buttons = findViewButtons(f.sidebar);
        QVERIFY(buttons);
        QQuickItem *helpBtn = findChildProp(buttons, "text", QStringLiteral("Keyboard shortcuts"));
        QQuickItem *filterBtn = findChildProp(buttons, "glyph", QStringLiteral("filter"));
        QQuickItem *viewBtn = findViewButton(buttons);
        QQuickItem *sortBtn = findSortButton(buttons);
        QVERIFY(helpBtn && filterBtn && viewBtn && sortBtn);

        // Initial state: help visible (!chooser), filter hidden (!chooser), columns view, sort lazy.
        QVERIFY(helpBtn->isVisible());
        QVERIFY(!filterBtn->isVisible());
        QCOMPARE(f.pane->property("viewMode").toString(), QStringLiteral("columns"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("columns"));
        QCOMPARE(viewBtn->property("text").toString(), QStringLiteral("Show as list"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-name"));
        QCOMPARE(sortBtn->property("text").toString(), QStringLiteral("Sorted by name"));
        QVERIFY(!sortBtn->property("active").toBool());
        QQuickItem *sortLoader = findSortMenuLoader(buttons);
        QVERIFY(sortLoader);
        QVERIFY(!sortLoader->property("active").toBool());

        // Select a file in columns view so the preview/details column appears.
        const int alphaRow = f.backend->folder()->indexOf(QStringLiteral("alpha.txt"));
        QVERIFY(alphaRow >= 0);
        QMetaObject::invokeMethod(f.backend, "selectRequested", Q_ARG(QString, QStringLiteral("alpha.txt")));
        QTRY_VERIFY(f.pane->property("details").value<QObject *>() != nullptr);

        // 1. Clicking the view button cycles columns -> list -> grid -> columns,
        //    updating glyph, tooltip text, and columns preview pane availability.
        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("list"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("list"));
        QCOMPARE(viewBtn->property("text").toString(), QStringLiteral("Show as grid"));
        QTRY_VERIFY(f.pane->property("details").value<QObject *>() == nullptr);

        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("grid"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("grid"));
        QCOMPARE(viewBtn->property("text").toString(), QStringLiteral("Show as columns"));
        QVERIFY(f.pane->property("details").value<QObject *>() == nullptr);

        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("columns"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("columns"));
        QCOMPARE(viewBtn->property("text").toString(), QStringLiteral("Show as list"));
        QTRY_VERIFY(f.pane->property("details").value<QObject *>() != nullptr);

        // 2. Keyboard shortcuts Ctrl+1 / Ctrl+2 / Ctrl+3 update viewMode and ViewButtons.
        QTest::keyClick(f.window, Qt::Key_2, Qt::ControlModifier);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("list"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("list"));

        QTest::keyClick(f.window, Qt::Key_3, Qt::ControlModifier);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("grid"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("grid"));

        QTest::keyClick(f.window, Qt::Key_1, Qt::ControlModifier);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("columns"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("columns"));

        // Ctrl+2 still works while editing the path bar (viewKeys: active && !modalOpen).
        QTest::keyClick(f.window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(f.pane->property("editingPath").toBool());
        QTest::keyClick(f.window, Qt::Key_2, Qt::ControlModifier);
        QTRY_COMPARE(f.pane->property("viewMode").toString(), QStringLiteral("list"));
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("list"));
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_VERIFY(!f.pane->property("editingPath").toBool());

        // 3. Ctrl+H toggles hidden files cleanly alongside ViewButtons.
        QVERIFY(!f.backend->folder()->showHidden());
        QTest::keyClick(f.window, Qt::Key_H, Qt::ControlModifier);
        QTRY_VERIFY(f.backend->folder()->showHidden());
        QTRY_COMPARE(f.backend->folder()->count(), 4);
        QTest::keyClick(f.window, Qt::Key_H, Qt::ControlModifier);
        QTRY_VERIFY(!f.backend->folder()->showHidden());
        QTRY_COMPARE(f.backend->folder()->count(), 3);

        // 4. Help button (?) toggles helpVisible and restores pane focus on dismiss.
        QVERIFY(!f.window->property("helpVisible").toBool());
        clickItem(f.window, helpBtn);
        QTRY_VERIFY(f.window->property("helpVisible").toBool());
        QVERIFY(!f.pane->property("viewKeys").toBool());
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_VERIFY(!f.window->property("helpVisible").toBool());
        QTRY_VERIFY(f.pane->hasActiveFocus());
        QTRY_VERIFY(f.pane->property("fileKeys").toBool());
    }

    void sortSaidStaysInsideANarrowPane()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        write(dir.filePath("a.txt"), "x");
        write(dir.filePath("b.txt"), "xx");
        // Split at the window's narrowest: each pane is as narrow as Files makes one.
        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("list"), QSize(720, 640), 2, 1);
        QVERIFY(f.ready);
        auto *said = f.rightPane->findChild<QQuickItem *>(QStringLiteral("sortSaid"));
        auto *words = f.rightPane->findChild<QQuickItem *>(QStringLiteral("sortSaidText"));
        auto *fade = said ? said->findChild<QObject *>(QStringLiteral("sortSaidFade")) : nullptr;
        QVERIFY(said && words && fade);
        const QString longWords = QStringLiteral("Biggest first, then the next biggest, and so on down to the smallest");
        const auto verifyContained = [&](const char *label) {
            QTRY_VERIFY(said->isVisible());
            // Let RowLayout and Row polish after a scale or text change.
            QTRY_VERIFY(said->parentItem()->width() > 0 && said->parentItem()->height() > 0);
            QTRY_VERIFY(words->width() > 0 && words->width() < words->property("implicitWidth").toReal());
            QTRY_VERIFY(said->width() > words->width());
            QTRY_VERIFY(said->height() > words->height());
            const qreal room = said->parentItem()->width();
            const qreal paneHeight = said->parentItem()->height();
            const QString state = QStringLiteral("%1: room=%2 paneH=%3 said=(%4,%5 %6x%7) words=(%8x%9 lines=%10)")
                                      .arg(QLatin1String(label))
                                      .arg(room)
                                      .arg(paneHeight)
                                      .arg(said->x())
                                      .arg(said->y())
                                      .arg(said->width())
                                      .arg(said->height())
                                      .arg(words->width())
                                      .arg(words->height())
                                      .arg(words->property("lineCount").toInt());
            QVERIFY2(words->property("lineCount").toInt() <= 2, qPrintable(state));
            QVERIFY2(said->width() <= room - 24 + 0.5, qPrintable(state));
            QVERIFY2(said->x() >= 0, qPrintable(state));
            QVERIFY2(said->x() + said->width() <= room + 0.5, qPrintable(state));
            QVERIFY2(said->y() >= 0, qPrintable(state));
            QVERIFY2(said->height() <= paneHeight, qPrintable(state));
            QVERIFY2(said->y() + said->height() <= paneHeight + 0.5, qPrintable(state));
        };
        // Words longer than the pane is wide, as the sort orders' are at twice
        // the text size or in a long language: they wrap, and nothing reaches
        // past the files.
        QMetaObject::invokeMethod(said, "say", Q_ARG(QVariant, QStringLiteral("sort-size")),
                                  Q_ARG(QVariant, longWords));
        verifyContained("1.0x");
        if (QTest::currentTestFailed())
            return;

        // At 2.0x textScale in the same narrow split pane, the two-line cap and
        // elide keep the toast bounded vertically instead of overflowing the pane.
        const qreal unscaledRoom = said->parentItem()->width();
        QTemporaryDir configDir;
        QVERIFY(configDir.isValid());
        const auto configEnv = envGuard("XDG_CONFIG_HOME", configDir.path());
        QVERIFY(QDir(configDir.path()).mkpath("omarchy"));
        write(configDir.filePath("omarchy/shell.toml"), "[font]\nbase-size = 24\n");
        f.theme.followSystemFont();
        QTRY_COMPARE_WITH_TIMEOUT(f.theme.textScale(), 2.0, 2000);
        // Wait for the widened sidebar to squeeze the split pane narrower.
        QTRY_VERIFY(said->parentItem()->width() < unscaledRoom);
        QMetaObject::invokeMethod(said, "say", Q_ARG(QVariant, QStringLiteral("sort-size")),
                                  Q_ARG(QVariant, longWords));
        verifyContained("2.0x");
        if (QTest::currentTestFailed())
            return;
        QVERIFY(words->property("truncated").toBool());

        // Re-pressing Ctrl+S mid-fade stops the fade first, snaps opacity back to 1,
        // and keeps the toast visible instead of letting the old fade hide it.
        QMetaObject::invokeMethod(f.rightPane, "focusView");
        QTRY_VERIFY(f.rightPane->property("keys").toBool());
        fade->setProperty("duration", 1500);
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(fade->property("running").toBool()
                                     && said->opacity() > 0.0 && said->opacity() < 1.0,
                                 2500);
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!fade->property("running").toBool());
        QCOMPARE(said->opacity(), 1.0);
        QVERIFY(said->isVisible());
        QTest::qWait(300);
        QVERIFY(!fade->property("running").toBool());
        QCOMPARE(said->opacity(), 1.0);
        QVERIFY(said->isVisible());
    }

    void typingNarrowsTheFolderInEveryView()
    {
        for (const QString &mode : {QStringLiteral("list"), QStringLiteral("grid"), QStringLiteral("columns")}) {
            QTemporaryDir dir;
            QVERIFY(QDir(dir.path()).mkpath("Projects"));
            write(dir.filePath("budget.ods"), "x");
            write(dir.filePath("poem.md"), "x");
            write(dir.filePath("plan.txt"), "x");

            FolioWindowFixture f(dir.path(), dir.path(), mode, QSize(1000, 640), 4);
            QVERIFY2(f.ready, qPrintable(mode));
            FolderModel *m = f.backend->folder();
            QQuickItem *pathBar = findVisibleItem(f.pane, [](QQuickItem *item) {
                return item->metaObject()->indexOfMethod("narrowBy(QVariant)") >= 0;
            });
            QVERIFY(pathBar);
            QMetaObject::invokeMethod(f.pane, "focusView");
            QTRY_VERIFY(f.pane->property("keys").toBool());

            // The first letter narrows the folder at once, and the typing goes on in the field.
            typeText(f.window, QStringLiteral("p"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("p"));
            QCOMPARE(m->count(), 3);
            QVERIFY(pathBar->property("searchFocused").toBool());
            typeText(f.window, QStringLiteral("La"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("pLa"));
            QCOMPARE(m->count(), 1);
            QCOMPARE(m->get(0).value("name").toString(), QStringLiteral("plan.txt"));
            QCOMPARE(m->query(), QString());

            // ↓ goes to the matches, the narrowing kept, with the cursor on the first.
            QTest::keyClick(f.window, Qt::Key_Down);
            QTRY_VERIFY(f.pane->property("keys").toBool());
            QCOMPARE(m->narrow(), QStringLiteral("pLa"));
            QTRY_COMPARE(f.pane->property("currentIndex").toInt(), 0);
            QCOMPARE(m->selectedPaths(), QStringList{dir.filePath("plan.txt")});

            // Typing again over the files goes on where the narrowing left off.
            typeText(f.window, QStringLiteral("n"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("pLan"));
            QVERIFY(pathBar->property("searchFocused").toBool());

            // Escape ends it, and the cursor stays on the item it was on.
            QTest::keyClick(f.window, Qt::Key_Escape);
            QTRY_COMPARE(m->narrow(), QString());
            QTRY_COMPARE(m->count(), 4);
            QTRY_VERIFY(f.pane->property("keys").toBool());
            QCOMPARE(m->selectedPaths(), QStringList{dir.filePath("plan.txt")});

            // A / typed while narrowing searches every folder below for the same text
            // (whether pressed from the field or from the files after ↓).
            write(dir.filePath("Projects/plan b.txt"), "x");
            typeText(f.window, QStringLiteral("plan"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("plan"));
            QTest::keyClick(f.window, Qt::Key_Down);
            QTRY_VERIFY(f.pane->property("keys").toBool());
            typeText(f.window, QStringLiteral("/"));
            QTRY_COMPARE(m->query(), QStringLiteral("plan"));
            QCOMPARE(m->narrow(), QString());
            QVERIFY(pathBar->property("searchFocused").toBool());
            QQuickItem *searchField = findVisibleItem(pathBar, [](QQuickItem *item) {
                return item->inherits("QQuickTextInput") && item->hasActiveFocus();
            });
            QVERIFY(searchField);
            QCOMPARE(searchField->property("text").toString(), QStringLiteral("plan"));
            QTRY_COMPARE(m->count(), 2);
            QTest::keyClick(f.window, Qt::Key_Escape);
            QTRY_COMPARE(m->query(), QString());
            QTRY_COMPARE(m->count(), 4);

            // Typing / directly in the narrowing field also promotes it to a search below.
            typeText(f.window, QStringLiteral("plan"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("plan"));
            typeText(f.window, QStringLiteral("/"));
            QTRY_COMPARE(m->query(), QStringLiteral("plan"));
            QCOMPARE(m->narrow(), QString());
            QTRY_COMPARE(m->count(), 2);
            QTest::keyClick(f.window, Qt::Key_Escape);
            QTRY_COMPARE(m->query(), QString());
            QTRY_COMPARE(m->count(), 4);

            // Enter opens the first match: into a folder, which ends the narrowing.
            typeText(f.window, QStringLiteral("proj"));
            QTRY_COMPARE(m->count(), 1);
            QTest::keyClick(f.window, Qt::Key_Return);
            QTRY_COMPARE(f.backend->path(), dir.filePath("Projects"));
            QCOMPARE(m->narrow(), QString());
            QTRY_COMPARE(m->count(), 1);
            QTRY_VERIFY(f.pane->property("keys").toBool());
            QVERIFY(!pathBar->property("searching").toBool());
            QTest::keyClick(f.window, Qt::Key_Backspace);
            QTRY_COMPARE(f.backend->path(), dir.path());
            QTRY_COMPARE(m->count(), 4);

            // Going to another folder while typing (Alt+← works from the
            // field, back into Projects here) ends the filter: nothing typed for this folder is left
            // to filter the next one.
            typeText(f.window, QStringLiteral("pl"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("pl"));
            QVERIFY(pathBar->property("searchFocused").toBool());
            QTest::keyClick(f.window, Qt::Key_Left, Qt::AltModifier);
            QTRY_COMPARE(f.backend->path(), dir.filePath("Projects"));
            QCOMPARE(m->narrow(), QString());
            QVERIFY(!pathBar->property("narrowing").toBool());
            QTRY_VERIFY(!pathBar->property("searching").toBool());
            QTRY_VERIFY(f.pane->property("keys").toBool());
            QTRY_COMPARE(m->count(), 1);
            typeText(f.window, QStringLiteral("b"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("b"));
            QCOMPARE(m->count(), 1);
            QTest::keyClick(f.window, Qt::Key_Escape);
            QTRY_COMPARE(m->narrow(), QString());
            QTRY_VERIFY(f.pane->property("keys").toBool());
            QTest::keyClick(f.window, Qt::Key_Backspace);
            QTRY_COMPARE(f.backend->path(), dir.path());
            QTRY_COMPARE(m->count(), 4);

            // Q is a letter too: it narrows, shows a no-matches placeholder (even
            // in columns), keeps the window open, and Escape restores the prior item.
            QMetaObject::invokeMethod(f.pane, "focusView");
            QTRY_VERIFY(f.pane->property("keys").toBool());
            const QStringList beforeQ = m->selectedPaths();
            QVERIFY(!beforeQ.isEmpty());
            typeText(f.window, QStringLiteral("q"));
            QTRY_COMPARE(m->narrow(), QStringLiteral("q"));
            QCOMPARE(m->count(), 0);
            QVERIFY(f.window->isVisible());
            const QString expectedEmpty = mode == QStringLiteral("columns")
                ? QStringLiteral("No matches")
                : QStringLiteral("Nothing matches \u201cq\u201d");
            QTRY_VERIFY2(findVisibleItem(f.pane, [&](QQuickItem *item) {
                return item->property("text").toString() == expectedEmpty;
            }) != nullptr, qPrintable(mode + ": missing " + expectedEmpty));
            QTest::keyClick(f.window, Qt::Key_Escape);
            QTRY_COMPARE(m->narrow(), QString());
            QCOMPARE(m->selectedPaths(), beforeQ);
        }
    }

    void viewButtonsSortMenuAndKeyboardOrdering()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("zdir"));

        const QString alphaPath = dir.filePath("alpha.txt");
        const QString betaPath = dir.filePath("beta.png");
        const QString gammaPath = dir.filePath("gamma.txt");
        write(alphaPath, QByteArray(10, 'a'));
        QImage img(24, 24, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(betaPath, "PNG"));
        // Pad gamma.txt to be strictly larger than beta.png so Size order is unambiguous.
        const qint64 betaSize = QFileInfo(betaPath).size();
        write(gammaPath, QByteArray(betaSize + 512, 'g'));

        const auto setMtime = [](const QString &path, const QDateTime &dt) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly));
            QVERIFY(file.setFileTime(dt, QFileDevice::FileModificationTime));
        };
        const QDateTime base(QDate(2025, 1, 10), QTime(12, 0, 0), QTimeZone::utc());
        setMtime(alphaPath, base);
        setMtime(gammaPath, base.addSecs(3600));
        setMtime(betaPath, base.addSecs(7200));
        // Put zdir's mtime between alpha.txt and gamma.txt so mixed Newest/Oldest
        // ordering is deterministic and visibly distinct from folders-first.
        {
            const QByteArray dirEncoded = QFile::encodeName(dir.filePath("zdir"));
            const qint64 secs = base.addSecs(1800).toSecsSinceEpoch();
            const struct timespec times[2] = {{secs, 0}, {secs, 0}};
            QCOMPARE(::utimensat(AT_FDCWD, dirEncoded.constData(), times, 0), 0);
        }

        FolioWindowFixture f(dir.path(), dir.path(), QStringLiteral("list"), QSize(1000, 640), 4);
        QVERIFY(f.ready);

        const auto folderNames = [&] {
            QStringList out;
            FolderModel *m = f.backend->folder();
            for (int i = 0; i < m->count(); ++i)
                out << m->get(i).value("name").toString();
            return out;
        };

        QQuickItem *buttons = findViewButtons(f.sidebar);
        QVERIFY(buttons);
        QQuickItem *sortBtn = findSortButton(buttons);
        QQuickItem *sortLoader = findSortMenuLoader(buttons);
        QVERIFY(sortBtn && sortLoader);
        QVERIFY(!sortLoader->property("active").toBool());

        // 1. Opening SortMenu lazily populates all 5 sort orders + separator + Folders first
        //    and checks the active order (with Folders first unchecked by default).
        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortLoader->property("active").toBool());
        QObject *sortMenu = sortLoader->property("item").value<QObject *>();
        QVERIFY(sortMenu);
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        QVERIFY(sortBtn->property("active").toBool());
        QCOMPARE(sortMenu->property("count").toInt(), 7);

        const QStringList expectedLabels{"Name", "Kind", "Newest", "Oldest", "Size"};
        for (int i = 0; i < expectedLabels.size(); ++i) {
            QQuickItem *entry = menuItemAt(sortMenu, i);
            QVERIFY(entry);
            QCOMPARE(entry->property("text").toString(), expectedLabels.at(i));
            QCOMPARE(entry->property("checked").toBool(), i == 0);
        }
        QQuickItem *foldersFirstItem = menuItemAt(sortMenu, 6);
        QVERIFY(foldersFirstItem);
        QCOMPARE(foldersFirstItem->property("text").toString(), QStringLiteral("Folders first"));
        QVERIFY(!foldersFirstItem->property("checked").toBool());

        // First open positions SortMenu cleanly above sortButton (never overlapping it).
        auto *firstBg = sortMenu->property("background").value<QQuickItem *>();
        QVERIFY(firstBg);
        QVERIFY2(firstBg->mapToScene(QPointF(0, firstBg->height())).y() <= sortBtn->mapToScene(QPointF(0, 0)).y() + 1,
                 qPrintable(QString("First-open SortMenu bottom %1 overlapped sortButton top %2")
                                .arg(firstBg->mapToScene(QPointF(0, firstBg->height())).y())
                                .arg(sortBtn->mapToScene(QPointF(0, 0)).y())));

        // Second click on sortButton closes SortMenu without changing sortMode.
        clickItem(f.window, sortBtn);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QVERIFY(!sortBtn->property("active").toBool());
        QCOMPARE(f.backend->folder()->sortMode(), QStringLiteral("name"));

        const auto chooseFromMenu = [&](int index, const QString &expectedMode,
                                        const QString &expectedGlyph, const QString &expectedTip) {
            clickItem(f.window, sortBtn);
            clickMenuItem(f.window, sortMenu, index);
            QTRY_VERIFY(!sortMenu->property("visible").toBool());
            QTRY_COMPARE(f.backend->folder()->sortMode(), expectedMode);
            QCOMPARE(sortBtn->property("glyph").toString(), expectedGlyph);
            QCOMPARE(sortBtn->property("text").toString(), expectedTip);
        };

        // 2. Selecting each sort order updates sortMode, button glyph/tip, checked state,
        //    and reorders files and folders mixed together by default (macOS style).
        chooseFromMenu(4, QStringLiteral("size"), QStringLiteral("sort-size"), QStringLiteral("Biggest first"));
        QTRY_COMPARE(folderNames(), (QStringList{"gamma.txt", "beta.png", "alpha.txt", "zdir"}));

        // Re-open to verify active checked indicator moved to Size.
        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        QQuickItem *nameItem = menuItemAt(sortMenu, 0);
        QQuickItem *sizeItem = menuItemAt(sortMenu, 4);
        QVERIFY(nameItem && sizeItem);
        QVERIFY(!nameItem->property("checked").toBool());
        QVERIFY(sizeItem->property("checked").toBool());
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());

        chooseFromMenu(2, QStringLiteral("modified"), QStringLiteral("sort-newest"), QStringLiteral("Newest first"));
        QTRY_COMPARE(folderNames(), (QStringList{"beta.png", "gamma.txt", "zdir", "alpha.txt"}));

        // Toggling "Folders first" in SortMenu moves zdir to the top in Newest order.
        clickItem(f.window, sortBtn);
        clickMenuItem(f.window, sortMenu, 6);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_VERIFY(f.backend->foldersFirst());
        QTRY_COMPARE(folderNames(), (QStringList{"zdir", "beta.png", "gamma.txt", "alpha.txt"}));

        // Toggling it back off restores mixed chronological ordering.
        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        QVERIFY(menuItemAt(sortMenu, 6)->property("checked").toBool());
        clickMenuItem(f.window, sortMenu, 6);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_VERIFY(!f.backend->foldersFirst());
        QTRY_COMPARE(folderNames(), (QStringList{"beta.png", "gamma.txt", "zdir", "alpha.txt"}));

        chooseFromMenu(3, QStringLiteral("oldest"), QStringLiteral("sort-oldest"), QStringLiteral("Oldest first"));
        QTRY_COMPARE(folderNames(), (QStringList{"alpha.txt", "zdir", "gamma.txt", "beta.png"}));

        chooseFromMenu(1, QStringLiteral("kind"), QStringLiteral("sort-kind"), QStringLiteral("Sorted by kind"));
        QTRY_COMPARE(folderNames(), (QStringList{"zdir", "beta.png", "alpha.txt", "gamma.txt"}));

        chooseFromMenu(0, QStringLiteral("name"), QStringLiteral("sort-name"), QStringLiteral("Sorted by name"));
        QTRY_COMPARE(folderNames(), (QStringList{"alpha.txt", "beta.png", "gamma.txt", "zdir"}));

        // What's picked from the menu is in sight there: nothing is said over the files.
        auto *said = f.pane->findChild<QQuickItem *>(QStringLiteral("sortSaid"));
        QVERIFY(said);
        QVERIFY(!said->isVisible());
        // Drawn over the files, never under their names.
        auto *files = said->parentItem()->property("item").value<QQuickItem *>();
        QVERIFY(files && files->parentItem() == said->parentItem());
        QVERIFY(said->z() > files->z());

        // 3. Keyboard sort stepping: Ctrl+S steps forward, Ctrl+Shift+S steps backward,
        //    each order said over the files for a moment.
        QMetaObject::invokeMethod(f.pane, "focusView");
        QTRY_VERIFY(f.pane->property("keys").toBool());
        const QList<QPair<QString, QString>> cycle{
            {QStringLiteral("kind"), QStringLiteral("sort-kind")},
            {QStringLiteral("modified"), QStringLiteral("sort-newest")},
            {QStringLiteral("oldest"), QStringLiteral("sort-oldest")},
            {QStringLiteral("size"), QStringLiteral("sort-size")},
            {QStringLiteral("name"), QStringLiteral("sort-name")},
        };
        for (const auto &[mode, glyph] : cycle) {
            QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier);
            QTRY_COMPARE(f.backend->folder()->sortMode(), mode);
            QCOMPARE(sortBtn->property("glyph").toString(), glyph);
            QVERIFY(said->isVisible());
            QCOMPARE(said->property("glyph").toString(), glyph);
            QCOMPARE(said->property("text").toString(), sortBtn->property("text").toString());
        }
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(f.backend->folder()->sortMode(), QStringLiteral("size"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-size"));
        QCOMPARE(said->property("text").toString(), QStringLiteral("Biggest first"));
        // It goes by itself.
        QTRY_VERIFY_WITH_TIMEOUT(!said->isVisible(), 3000);
        // S alone is a letter like any other: it's typed, and narrows the folder.
        typeText(f.window, QStringLiteral("s"));
        QTRY_COMPARE(f.backend->folder()->narrow(), QStringLiteral("s"));
        QCOMPARE(f.backend->folder()->sortMode(), QStringLiteral("size"));
        QVERIFY(!said->isVisible());
        // Ctrl+S still steps sort while the filter bar has focus (viewKeys).
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(f.backend->folder()->sortMode(), QStringLiteral("name"));
        QVERIFY(said->isVisible());
        QCOMPARE(said->property("text").toString(), QStringLiteral("Sorted by name"));
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(f.backend->folder()->sortMode(), QStringLiteral("size"));
        QCOMPARE(said->property("text").toString(), QStringLiteral("Biggest first"));
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_COMPARE(f.backend->folder()->narrow(), QString());
        QMetaObject::invokeMethod(f.pane, "focusView");
        QTRY_VERIFY(f.pane->property("keys").toBool());

        // 4. Opening SortMenu while editing the path (Ctrl+L) dismisses path editing first
        //    so PathBar's focus-loss handler cannot steal focus out from under the menu.
        QTest::keyClick(f.window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(f.pane->property("editingPath").toBool());
        clickItem(f.window, sortBtn);
        QTRY_VERIFY(!f.pane->property("editingPath").toBool());
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        QVERIFY(sortBtn->property("active").toBool());

        // Keyboard navigation inside SortMenu (Down + Return) selects an entry cleanly.
        QTest::keyClick(f.window, Qt::Key_Down);
        QTest::keyClick(f.window, Qt::Key_Return);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_COMPARE(f.backend->folder()->sortMode(), QStringLiteral("name"));

        // Ctrl+Alt+S directly toggles "Folders first" from the keyboard, and
        // sort/folders-first shortcuts are blocked while HelpOverlay is open.
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(f.backend->foldersFirst());
        QTRY_COMPARE(folderNames(), (QStringList{"zdir", "alpha.txt", "beta.png", "gamma.txt"}));
        QVERIFY(said->isVisible());
        QCOMPARE(said->property("text").toString(), QStringLiteral("Folders first"));
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(!f.backend->foldersFirst());
        QCOMPARE(said->property("text").toString(), QStringLiteral("Folders mixed in"));
        QTRY_COMPARE(folderNames(), (QStringList{"alpha.txt", "beta.png", "gamma.txt", "zdir"}));

        f.window->setProperty("helpVisible", true);
        QTRY_VERIFY(f.pane->property("modalOpen").toBool());
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier);
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::keyClick(f.window, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
        QCoreApplication::processEvents();
        QCOMPARE(f.backend->folder()->sortMode(), QStringLiteral("name"));
        QVERIFY(!f.backend->foldersFirst());
        f.window->setProperty("helpVisible", false);
        QTRY_VERIFY(!f.pane->property("modalOpen").toBool());

        // 5. RTL positioning: openMenu anchors the menu above the button aligned to its right edge.
        const Qt::LayoutDirection savedDir = QGuiApplication::layoutDirection();
        const auto restoreDir = qScopeGuard([savedDir] { QGuiApplication::setLayoutDirection(savedDir); });
        QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        QTRY_VERIFY(f.window->property("contentItem").value<QQuickItem *>() != nullptr);
        QTRY_VERIFY(f.sidebar->mapToScene(QPointF(0, 0)).x() > f.window->width() / 2);

        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        auto *menuBg = sortMenu->property("background").value<QQuickItem *>();
        QVERIFY(menuBg);
        const QPointF btnTopLeft = sortBtn->mapToScene(QPointF(0, 0));
        const qreal btnRight = btnTopLeft.x() + sortBtn->width();
        const QPointF menuTopLeft = menuBg->mapToScene(QPointF(0, 0));
        const qreal menuRight = menuTopLeft.x() + menuBg->width();
        QVERIFY2(menuTopLeft.y() + menuBg->height() <= btnTopLeft.y() + 2,
                 qPrintable(QString("RTL SortMenu bottom %1 not above button top %2")
                                .arg(menuTopLeft.y() + menuBg->height()).arg(btnTopLeft.y())));
        QVERIFY2(qAbs(menuRight - btnRight) <= 4.0,
                 qPrintable(QString("RTL SortMenu right %1 not aligned with button right %2")
                                .arg(menuRight).arg(btnRight)));
        QVERIFY2(menuTopLeft.x() >= 0 && menuRight <= f.window->width() + 2,
                 qPrintable(QString("RTL SortMenu [%1, %2] outside window width %3")
                                .arg(menuTopLeft.x()).arg(menuRight).arg(f.window->width())));
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
    }

    void viewButtonsSplitPaneAndSearchInteraction()
    {
        QTemporaryDir home, dir;
        write(dir.filePath("doc_a_small.txt"), QByteArray(10, 's'));
        write(dir.filePath("doc_z_big.txt"), QByteArray(400, 'b'));
        write(dir.filePath("other.txt"), QByteArray(50, 'o'));

        FolioWindowFixture f(home.path(), dir.path(), QStringLiteral("columns"), QSize(1280, 680), 3, 400);
        QVERIFY(f.ready);

        QQuickItem *buttons = findViewButtons(f.sidebar);
        QVERIFY(buttons);
        QTRY_VERIFY(buttons->mapToScene(QPointF(0, buttons->height())).y() <= f.window->height());
        QQuickItem *viewBtn = findViewButton(buttons);
        QQuickItem *sortBtn = findSortButton(buttons);
        QQuickItem *sortLoader = findSortMenuLoader(buttons);
        QVERIFY(viewBtn && sortBtn && sortLoader);

        // 1. Focus leftPane: ViewButtons controls ONLY leftPane, leaving rightPane untouched.
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.leftPane);
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("columns"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-name"));

        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.leftPane->property("viewMode").toString(), QStringLiteral("list"));
        QCOMPARE(f.rightPane->property("viewMode").toString(), QStringLiteral("columns"));

        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortLoader->property("active").toBool());
        QObject *sortMenu = sortLoader->property("item").value<QObject *>();
        QVERIFY(sortMenu);
        clickMenuItem(f.window, sortMenu, 4); // Size
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_COMPARE(f.leftBackend->folder()->sortMode(), QStringLiteral("size"));
        QCOMPARE(f.rightBackend->folder()->sortMode(), QStringLiteral("name"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-size"));

        // 2. Focus rightPane: ViewButtons immediately reflects rightPane and controls ONLY rightPane.
        QMetaObject::invokeMethod(f.rightPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.rightPane);
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("columns"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-name"));

        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.rightPane->property("viewMode").toString(), QStringLiteral("list"));
        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.rightPane->property("viewMode").toString(), QStringLiteral("grid"));
        QCOMPARE(f.leftPane->property("viewMode").toString(), QStringLiteral("list"));

        clickItem(f.window, sortBtn);
        QTRY_VERIFY(sortMenu->property("visible").toBool());
        QQuickItem *rightNameItem = menuItemAt(sortMenu, 0);
        QQuickItem *rightSizeItem = menuItemAt(sortMenu, 4);
        QVERIFY(rightNameItem && rightSizeItem);
        QVERIFY(rightNameItem->property("checked").toBool());
        QVERIFY(!rightSizeItem->property("checked").toBool());
        clickMenuItem(f.window, sortMenu, 2); // Newest
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_COMPARE(f.rightBackend->folder()->sortMode(), QStringLiteral("modified"));
        QCOMPARE(f.leftBackend->folder()->sortMode(), QStringLiteral("size"));

        // Switching back to leftPane reflects leftPane's list + size state again.
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.leftPane);
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("list"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-size"));

        // 3. Closing the active right split pane (Ctrl+W) rebinds ViewButtons cleanly to leftPane.
        QMetaObject::invokeMethod(f.rightPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.rightPane);
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("grid"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-newest"));
        QTest::keyClick(f.window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!f.window->property("split").toBool());
        QCOMPARE(f.window->property("activePane").value<QQuickItem *>(), f.leftPane);
        QCOMPARE(viewBtn->property("glyph").toString(), QStringLiteral("list"));
        QCOMPARE(sortBtn->property("glyph").toString(), QStringLiteral("sort-size"));

        // 4. Cross-PR flow: Search bar (/) + ViewButtons view switch + SortMenu sort order.
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_VERIFY(f.leftPane->property("paneKeys").toBool());
        QTest::keyClick(f.window, Qt::Key_Slash);
        QTRY_VERIFY(f.window->activeFocusItem() != nullptr && f.leftPane->property("typing").toBool());
        for (const char ch : QByteArray("doc"))
            QTest::keyClick(f.window, ch);
        QTest::keyClick(f.window, Qt::Key_Return);
        QTRY_COMPARE(f.leftBackend->folder()->query(), QStringLiteral("doc"));
        QTRY_VERIFY(f.leftBackend->folder()->count() == 2
                    && f.leftBackend->folder()->get(0).value("name").toString() == QStringLiteral("doc_z_big.txt")
                    && f.leftBackend->folder()->get(1).value("name").toString() == QStringLiteral("doc_a_small.txt"));

        // Switching view mode and sort order via ViewButtons preserves active search results
        // and flips their order from Size (doc_z_big, doc_a_small) to Name (doc_a_small, doc_z_big).
        clickItem(f.window, viewBtn);
        QTRY_COMPARE(f.leftPane->property("viewMode").toString(), QStringLiteral("grid"));
        QCOMPARE(f.leftBackend->folder()->query(), QStringLiteral("doc"));
        QCOMPARE(f.leftBackend->folder()->count(), 2);

        clickItem(f.window, sortBtn);
        clickMenuItem(f.window, sortMenu, 0); // Name
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_COMPARE(f.leftBackend->folder()->sortMode(), QStringLiteral("name"));
        QCOMPARE(f.leftBackend->folder()->query(), QStringLiteral("doc"));
        QTRY_VERIFY(f.leftBackend->folder()->count() == 2
                    && f.leftBackend->folder()->get(0).value("name").toString() == QStringLiteral("doc_a_small.txt")
                    && f.leftBackend->folder()->get(1).value("name").toString() == QStringLiteral("doc_z_big.txt"));

        // Escape clears the search while preserving the chosen view mode and sort order.
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_VERIFY(f.leftPane->property("keys").toBool());
        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_COMPARE(f.leftBackend->folder()->query(), QString());
        QTRY_COMPARE(f.leftBackend->folder()->count(), 3);
        QCOMPARE(f.leftPane->property("viewMode").toString(), QStringLiteral("grid"));
        QCOMPARE(f.leftBackend->folder()->sortMode(), QStringLiteral("name"));

        // 5. Tab navigation moves between sidebar and pane, skipping ViewButtons (Qt.NoFocus).
        QTest::keyClick(f.window, Qt::Key_Tab);
        QTRY_VERIFY(f.sidebar->hasActiveFocus());
        QVERIFY(!viewBtn->hasActiveFocus() && !sortBtn->hasActiveFocus());
        QTest::keyClick(f.window, Qt::Key_Tab);
        QTRY_VERIFY(f.leftPane->hasActiveFocus());
        QVERIFY(!f.sidebar->hasActiveFocus());
    }

    void columnsNavigationPopulatesSynchronouslyWithoutRowZeroFlash()
    {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QVERIFY(QDir(home.path()).mkpath("00_alpha"));
        write(home.filePath("00_alpha/a.txt"), "alpha");
        for (int i = 0; i < 36; ++i)
            QVERIFY(QDir(home.path()).mkpath(QString("01_pad%1").arg(i, 2, 10, QLatin1Char('0'))));
        write(home.filePath(".secret"), "hidden");
        const QString work = home.filePath("work");
        const QString filesOnly = home.filePath("work/files_only");
        QVERIFY(QDir(home.path()).mkpath("work/files_only"));
        write(home.filePath("work/notes.txt"), "hello columns");
        write(home.filePath("work/files_only/readme.txt"), "inside file");

        Backend backend(home.path());
        backend.folder()->setShowHidden(true);
        backend.navigate(work);
        backend.chooseSort("modified");
        backend.navigate(home.path());
        FileOps fileOps;
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        std::unique_ptr<QQmlPropertyMap> pluginHost(QQmlPropertyMap::create());
        pluginHost->insert("views", QVariantMap{});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("plugins", pluginHost.get());
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 1280; height: 480; visible: true
                property string viewMode: "columns"
                property real zoom: 1
                property var activePane: pane
                property bool split: false
                property bool helpVisible: false
                property bool chooserTyping: false
                property bool chooserAsking: false
                property bool record: false
                property var cols: null
                property var seenCurrent: []
                property var seenSelected: []
                property var seenPreview: []
                readonly property alias drags: drags
                FileDrag { id: drags }
                FolderPane {
                    id: pane
                    objectName: "pane"
                    anchors.fill: parent
                    focus: true
                    onCurrentChanged: if (win.record) win.seenCurrent = win.seenCurrent.concat([current.name || ""])
                }
                Connections {
                    target: win.cols
                    function onSelectedChanged() { if (win.record) win.seenSelected = win.seenSelected.concat([win.cols.selected.name || ""]) }
                }
                Connections {
                    target: pane.details
                    function onItemChanged() { if (win.record) win.seenPreview = win.seenPreview.concat([pane.details.item.name || ""]) }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsNoFlashTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *pane = window->findChild<QQuickItem *>("pane");
        QVERIFY(pane);

        // Warm caches for home, work, and filesOnly.
        QTRY_VERIFY(!backend.folder()->loading() && backend.folder()->rowCount() >= 38);
        backend.navigate(work);
        QTRY_VERIFY(!backend.folder()->loading() && backend.folder()->rowCount() == 2);
        backend.navigate(filesOnly);
        QTRY_VERIFY(!backend.folder()->loading() && backend.folder()->rowCount() == 1);
        backend.navigate(home.path());
        QTRY_VERIFY(!backend.folder()->loading() && backend.folder()->rowCount() >= 38);

        // Locate FolderColumns and its insideFolder model.
        QQuickItem *columns = nullptr;
        FolderModel *insideModel = nullptr;
        for (auto *item : pane->findChildren<QQuickItem *>()) {
            if (item->property("columnWidth").isValid() && item->property("selected").isValid()) {
                columns = item;
                break;
            }
        }
        QVERIFY(columns);
        for (auto *m : columns->findChildren<FolderModel *>()) {
            if (m != backend.folder()) {
                insideModel = m;
                break;
            }
        }
        QVERIFY(insideModel);

        // 1. Navigating into `work` (at the bottom of `home`) must synchronously
        // mark the new `home` ancestor column shown, populate it from cache,
        // and scroll `work` into view — with no blank frame waiting on Qt.callLater.
        backend.navigate(work);
        QQuickItem *homeAncestor = nullptr;
        QQuickItem *homeList = nullptr;
        std::function<void(QQuickItem *)> findHome = [&](QQuickItem *item) {
            if (homeAncestor)
                return;
            if (item->property("shown").isValid() && item->property("path").toString() == home.path()) {
                homeAncestor = item;
                for (auto *child : item->childItems()) {
                    if (qobject_cast<FolderModel *>(child->property("model").value<QObject *>())) {
                        homeList = child;
                        break;
                    }
                }
                return;
            }
            for (auto *child : item->childItems())
                findHome(child);
        };
        findHome(columns);
        QVERIFY(homeAncestor);
        QVERIFY(homeAncestor->property("shown").toBool());
        QVERIFY(homeList);
        auto *homeModel = qobject_cast<FolderModel *>(homeList->property("model").value<QObject *>());
        QVERIFY(homeModel);
        QVERIFY(homeModel->rowCount() >= 38);
        QVERIFY(homeList->property("contentY").toReal() > 0.0);

        // 2. Select `notes.txt` in `work` so PreviewPane is open, then step back
        // to `home` via goUp() and forward again. Neither pane.current,
        // columns.selected, insideFolder.path, nor PreviewPane may ever flash
        // row 0 (`00_alpha`).
        QTRY_VERIFY(!backend.folder()->loading());
        const int notesRow = backend.folder()->indexOf("notes.txt");
        QVERIFY(notesRow >= 0);
        QMetaObject::invokeMethod(columns, "select", Q_ARG(QVariant, notesRow), Q_ARG(QVariant, false));
        QTRY_COMPARE(pane->property("current").toMap().value("name").toString(), QString("notes.txt"));
        QTRY_VERIFY(pane->property("details").value<QObject *>() != nullptr);

        QStringList seenInside;
        QObject spyGuard;
        QObject::connect(insideModel, &FolderModel::pathChanged, &spyGuard, [&] {
            seenInside << insideModel->path();
        });
        root->setProperty("cols", QVariant::fromValue<QObject *>(columns));
        root->setProperty("record", true);

        const QString alphaPath = home.filePath("00_alpha");
        backend.goUp();
        QCOMPARE(backend.path(), home.path());
        QCOMPARE(pane->property("current").toMap().value("name").toString(), QString("work"));
        QCOMPARE(columns->property("selected").toMap().value("name").toString(), QString("work"));
        QCOMPARE(insideModel->path(), work);
        QVERIFY(!root->property("seenCurrent").toStringList().contains("00_alpha"));
        QVERIFY(!root->property("seenSelected").toStringList().contains("00_alpha"));
        QVERIFY(!seenInside.contains(alphaPath));
        QVERIFY(!root->property("seenPreview").toStringList().contains("00_alpha"));

        // Step back into `work`, then into `files_only` (selecting `readme.txt`),
        // then back up to `work` and back up to `home`.
        backend.navigate(work);
        QCOMPARE(backend.path(), work);
        backend.navigate(filesOnly);
        QCOMPARE(backend.path(), filesOnly);
        QCOMPARE(pane->property("current").toMap().value("name").toString(), QString("readme.txt"));
        backend.goUp();
        QCOMPARE(backend.path(), work);
        QCOMPARE(pane->property("current").toMap().value("name").toString(), QString("files_only"));
        backend.goUp();
        QCOMPARE(backend.path(), home.path());
        QCOMPARE(pane->property("current").toMap().value("name").toString(), QString("work"));
        QCOMPARE(columns->property("selected").toMap().value("name").toString(), QString("work"));
        QVERIFY(!root->property("seenCurrent").toStringList().contains("00_alpha"));
        QVERIFY(!root->property("seenSelected").toStringList().contains("00_alpha"));
        QVERIFY(!seenInside.contains(alphaPath));
        QVERIFY(!root->property("seenPreview").toStringList().contains("00_alpha"));
    }

    void folderArrowModifiersAreIgnored_data()
    {
        QTest::addColumn<QString>("viewType");
        QTest::newRow("columns") << QStringLiteral("FolderColumns");
        QTest::newRow("list") << QStringLiteral("FolderList");
        QTest::newRow("grid") << QStringLiteral("FolderGrid");
    }

    void folderArrowModifiersAreIgnored()
    {
        QFETCH(QString, viewType);
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("files/alpha"));
        write(home.filePath("files/alpha/inside.txt"), "x");
        for (int i = 0; i < 12; ++i)
            write(home.filePath(QString("files/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");

        Backend backend(home.path());
        const QString filesPath = home.filePath("files");
        backend.navigate(filesPath);
        QTRY_COMPARE(backend.folder()->rowCount(), 13);

        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});

        QmlTestHost host(&thumbnails);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("fileOps", &fileOps);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});

        QVERIFY2(host.loadData(QString(R"(
            import QtQuick
            Window {
                width: 720; height: 480; visible: true
                property alias cursor: folderView.currentIndex
                property int parentArrows: 0
                Item {
                    anchors.fill: parent
                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_Left || event.key === Qt.Key_Right
                                || event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
                            parentArrows++
                            event.accepted = true
                        }
                    }
                    %1 {
                        id: folderView
                        anchors.fill: parent
                        Component.onCompleted: focusView()
                    }
                }
                function letGo() { folderView.letGo() }
                function selectRow(row) { folderView.select(row, false) }
                function focusView() { folderView.focusView() }
            }
        )").arg(viewType).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/ArrowModifiersTest.qml"), true),
                 qPrintable(host.lastError));
        QObject *root = host.root.get();
        QQuickWindow *window = host.window;

        FolderModel *folder = backend.folder();
        QVERIFY(QMetaObject::invokeMethod(root, "selectRow", Q_ARG(QVariant, 0)));
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 1);
        QVERIFY(folder->get(0).value("isDir").toBool());

        // Alt and Meta arrow combos, and any of them with Shift (Ctrl+Shift too),
        // must not move the cursor, alter selection, expand a folder, navigate,
        // or swallow the key. Ctrl alone moves the cursor (checked below).
        const QList<Qt::KeyboardModifiers> blockedMods = {
            Qt::AltModifier,
            Qt::MetaModifier,
            Qt::ControlModifier | Qt::ShiftModifier,
            Qt::AltModifier | Qt::ShiftModifier,
            Qt::MetaModifier | Qt::ShiftModifier,
        };
        const QList<Qt::Key> arrows = { Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down };
        int expectedParentArrows = 0;
        for (Qt::KeyboardModifiers mods : blockedMods) {
            for (Qt::Key key : arrows) {
                QTest::keyClick(window, key, mods);
                ++expectedParentArrows;
                QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
                QCOMPARE(root->property("cursor").toInt(), 0);
                QCOMPARE(folder->selectedCount(), 1);
                QVERIFY(!folder->isExpanded(0));
                QCOMPARE(backend.path(), filesPath);
            }
        }

        // In list and columns views, Ctrl+Left/Right don't step into or out of
        // a folder either: Ctrl only moves the cursor up and down there.
        if (viewType != QStringLiteral("FolderGrid")) {
            for (Qt::Key key : { Qt::Key_Left, Qt::Key_Right }) {
                QTest::keyClick(window, key, Qt::ControlModifier);
                ++expectedParentArrows;
                QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
                QCOMPARE(root->property("cursor").toInt(), 0);
                QCOMPARE(folder->selectedCount(), 1);
                QVERIFY(!folder->isExpanded(0));
                QCOMPARE(backend.path(), filesPath);
            }
        }

        // In list and columns views, Shift+Left/Right are not selection gestures and
        // must not trigger tree expand/collapse or folder navigation either.
        if (viewType != QStringLiteral("FolderGrid")) {
            for (Qt::Key key : { Qt::Key_Left, Qt::Key_Right }) {
                QTest::keyClick(window, key, Qt::ShiftModifier);
                ++expectedParentArrows;
                QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
                QCOMPARE(root->property("cursor").toInt(), 0);
                QCOMPARE(folder->selectedCount(), 1);
                QVERIFY(!folder->isExpanded(0));
                QCOMPARE(backend.path(), filesPath);
            }
        }

        // With no cursor, modified Down must not snap to item 0 in any view (notably FolderGrid).
        QVERIFY(QMetaObject::invokeMethod(root, "letGo"));
        QCOMPARE(root->property("cursor").toInt(), -1);
        for (Qt::KeyboardModifiers mods : { Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier }) {
            QTest::keyClick(window, Qt::Key_Down, mods);
            ++expectedParentArrows;
            QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
            QCOMPARE(root->property("cursor").toInt(), -1);
        }

        // Plain Down snaps to item 0 and is consumed by the view; Shift+Down extends selection.
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 1);

        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
        QVERIFY(root->property("cursor").toInt() > 0);
        QVERIFY(folder->selectedCount() > 1);

        // Plain Up returns to 0 (collapsing selection); plain Right/Left still work per view.
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(folder->selectedCount(), 1);

        if (viewType == QStringLiteral("FolderGrid")) {
            QTest::keyClick(window, Qt::Key_Right);
            QCOMPARE(root->property("cursor").toInt(), 1);
            QTest::keyClick(window, Qt::Key_Left);
            QCOMPARE(root->property("cursor").toInt(), 0);
            QTest::keyClick(window, Qt::Key_Right, Qt::ShiftModifier);
            QCOMPARE(root->property("cursor").toInt(), 1);
            QCOMPARE(folder->selectedCount(), 2);
        } else if (viewType == QStringLiteral("FolderList")) {
            QTest::keyClick(window, Qt::Key_Right);
            QTRY_VERIFY(folder->isExpanded(0));
            QTest::keyClick(window, Qt::Key_Left);
            QTRY_VERIFY(!folder->isExpanded(0));
        } else {
            QTest::keyClick(window, Qt::Key_Right);
            QTRY_COMPARE(backend.path(), home.filePath("files/alpha"));
            QTest::keyClick(window, Qt::Key_Left);
            QTRY_COMPARE(backend.path(), filesPath);
        }
        QCOMPARE(root->property("parentArrows").toInt(), expectedParentArrows);
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    void folderPaneArrowShortcutsWorkAcrossViews_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("columns") << QStringLiteral("columns");
        QTest::newRow("list") << QStringLiteral("list");
        QTest::newRow("grid") << QStringLiteral("grid");
    }

    void folderPaneArrowShortcutsWorkAcrossViews()
    {
        QFETCH(QString, mode);
        QTemporaryDir home, plugins;
        QVERIFY(QDir(home.path()).mkpath("sub"));
        for (int i = 0; i < 12; ++i)
            write(home.filePath(QString("sub/item-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");

        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        Places places(home.path());
        FileOps fileOps;
        Plugins bundled("en", {plugins.path()}, home.filePath("folio.conf"));
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});

        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("plugins", &bundled);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", &places);

        QQmlComponent component(&engine);
        component.setData(QString(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 900; height: 620; visible: true
                property string viewMode: "%1"
                property real zoom: 1
                property bool split: false
                property bool helpVisible: false
                property var activePane: null
                function raise() {}
                function requestActivate() {}
                FolderPane { id: pane; anchors.fill: parent; focus: true }
                Component.onCompleted: activePane = pane
                readonly property var paneItem: pane
            }
        )").arg(mode).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/PaneArrowShortcutsTest.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *pane = root->property("paneItem").value<QObject *>();

        const QString subPath = home.filePath("sub");
        backend.navigate(home.path());
        QTRY_COMPARE(backend.path(), home.path());
        backend.navigate(subPath);
        QTRY_COMPARE(backend.folder()->count(), 12);
        QVERIFY(QMetaObject::invokeMethod(pane, "focusView"));

        // Move to a middle row where both Up and Down can move, then check that
        // Ctrl+arrows move the cursor alone: the selection stays, and nothing
        // navigates.
        QTest::keyClick(window, Qt::Key_Down);
        const int rowAfterDown = pane->property("currentIndex").toInt();
        QVERIFY(rowAfterDown > 0 && rowAfterDown < 11);
        const QStringList selectedBefore = backend.folder()->selectedPaths();
        QCOMPARE(selectedBefore.size(), 1);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        const int rowAfterCtrlDown = pane->property("currentIndex").toInt();
        QVERIFY(rowAfterCtrlDown > rowAfterDown);
        QCOMPARE(backend.folder()->selectedPaths(), selectedBefore);
        // Ctrl+Space toggles the cursor's item without opening a preview.
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(backend.folder()->selectedCount(), 2);
        QVERIFY(!backend.previewing());
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(backend.folder()->selectedPaths(), selectedBefore);
        QVERIFY(!backend.previewing());
        QTest::keyClick(window, Qt::Key_Up, Qt::ControlModifier);
        QCOMPARE(pane->property("currentIndex").toInt(), rowAfterDown);
        QCOMPARE(backend.folder()->selectedPaths(), selectedBefore);
        QTest::keyClick(window, Qt::Key_Left, Qt::ControlModifier);
        QCOMPARE(pane->property("currentIndex").toInt(),
                 mode == QStringLiteral("grid") ? rowAfterDown - 1 : rowAfterDown);
        QCOMPARE(backend.path(), subPath);
        QCOMPARE(backend.folder()->selectedPaths(), selectedBefore);
        QTest::keyClick(window, Qt::Key_Right, Qt::ControlModifier);
        QCOMPARE(pane->property("currentIndex").toInt(), rowAfterDown);
        QCOMPARE(backend.path(), subPath);
        QCOMPARE(backend.folder()->selectedPaths(), selectedBefore);

        // Alt+Left goes back, Alt+Right goes forward, and Alt+Up goes up.
        QTest::keyClick(window, Qt::Key_Left, Qt::AltModifier);
        QTRY_COMPARE(backend.path(), home.path());
        QTest::keyClick(window, Qt::Key_Right, Qt::AltModifier);
        QTRY_COMPARE(backend.path(), subPath);
        QTest::keyClick(window, Qt::Key_Up, Qt::AltModifier);
        QTRY_COMPARE(backend.path(), home.path());
    }

    void ctrlSpaceAddsTheCursorsItem_data()
    {
        QTest::addColumn<QString>("viewType");
        QTest::newRow("columns") << QStringLiteral("FolderColumns");
        QTest::newRow("list") << QStringLiteral("FolderList");
        QTest::newRow("grid") << QStringLiteral("FolderGrid");
    }

    void ctrlSpaceAddsTheCursorsItem()
    {
        // Picking items that aren't next to each other from the keyboard:
        // Ctrl+arrows move the cursor alone and Ctrl+Space adds or removes
        // the item under it (#248).
        QFETCH(QString, viewType);
        QTemporaryDir home;
        for (int i = 0; i < 6; ++i)
            write(home.filePath(QString("file-%1.txt").arg(i)), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 6);

        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QmlTestHost host(&thumbnails);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("fileOps", &fileOps);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});

        // One item a row in the grid too, so ↓ is the next item in every view.
        QVERIFY2(host.loadData(QString(R"(
            import QtQuick
            Window {
                width: viewWidth; height: 480; visible: true
                readonly property int viewWidth: "%1" === "FolderGrid" ? 200 : 720
                property alias cursor: folderView.currentIndex
                %1 {
                    id: folderView
                    anchors.fill: parent
                    Component.onCompleted: focusView()
                }
                function selectRow(row) { folderView.select(row, false) }
            }
        )").arg(viewType).toUtf8(), QUrl::fromLocalFile(sourceFolder() + "/CtrlSpaceTest.qml"), true),
                 qPrintable(host.lastError));
        QObject *root = host.root.get();
        QQuickWindow *window = host.window;
        FolderModel *folder = backend.folder();
        auto names = [folder] {
            QStringList list;
            for (const QString &path : folder->selectedPaths())
                list << QFileInfo(path).fileName();
            list.sort();
            return list;
        };

        QVERIFY(QMetaObject::invokeMethod(root, "selectRow", Q_ARG(QVariant, 0)));
        QCOMPARE(names(), QStringList({"file-0.txt"}));

        // Two down with Ctrl: the cursor moves, the selection doesn't.
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 2);
        QCOMPARE(names(), QStringList({"file-0.txt"}));

        // Ctrl+Space adds the cursor's item to the selection.
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({"file-0.txt", "file-2.txt"}));

        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({"file-0.txt", "file-2.txt", "file-4.txt"}));

        // Again on the same item takes it out.
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({"file-0.txt", "file-2.txt"}));

        // Ctrl+↓ past the last item stays put.
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 5);
        QCOMPARE(names(), QStringList({"file-0.txt", "file-2.txt"}));

        // A plain arrow goes back to selecting what the cursor lands on.
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(root->property("cursor").toInt(), 4);
        QCOMPARE(names(), QStringList({"file-4.txt"}));

        // Ctrl+Space sets the Shift-range anchor to the cursor's item.
        QVERIFY(QMetaObject::invokeMethod(root, "selectRow", Q_ARG(QVariant, 0)));
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 2);
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({"file-0.txt", "file-2.txt"}));
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(root->property("cursor").toInt(), 3);
        QCOMPARE(names(), QStringList({"file-2.txt", "file-3.txt"}));
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    void ctrlArrowsMoveHorizontallyInMultiColumnGrid()
    {
        QTemporaryDir home;
        for (int i = 0; i < 8; ++i)
            write(home.filePath(QString("item-%1.txt").arg(i)), "x");
        Backend backend(home.path());
        backend.navigate(home.path());
        QTRY_COMPARE(backend.folder()->rowCount(), 8);

        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QmlTestHost host(&thumbnails);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("fileOps", &fileOps);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});

        QVERIFY2(host.loadData(R"(
            import QtQuick
            Window {
                width: 720; height: 480; visible: true
                property alias cursor: grid.currentIndex
                property alias columns: grid.columns
                FolderGrid {
                    id: grid
                    anchors.fill: parent
                    Component.onCompleted: focusView()
                }
                function selectRow(row) { grid.select(row, false) }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/MultiColumnGridCtrlArrowsTest.qml"), true),
                 qPrintable(host.lastError));
        QObject *root = host.root.get();
        QQuickWindow *window = host.window;
        FolderModel *folder = backend.folder();
        QVERIFY(root->property("columns").toInt() > 1);

        auto names = [folder] {
            QStringList list;
            for (const QString &path : folder->selectedPaths())
                list << QFileInfo(path).fileName();
            list.sort();
            return list;
        };

        QVERIFY(QMetaObject::invokeMethod(root, "selectRow", Q_ARG(QVariant, 0)));
        QCOMPARE(names(), QStringList({"item-0.txt"}));

        // Ctrl+Right steps across columns without changing the selection.
        QTest::keyClick(window, Qt::Key_Right, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Right, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 2);
        QCOMPARE(names(), QStringList({"item-0.txt"}));

        // Ctrl+Space adds item 2; Ctrl+Left steps back without changing the selection.
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({"item-0.txt", "item-2.txt"}));
        QTest::keyClick(window, Qt::Key_Left, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 1);
        QCOMPARE(names(), QStringList({"item-0.txt", "item-2.txt"}));
        QTest::keyClick(window, Qt::Key_Left, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 0);
        // Ctrl+Left at index 0 stays put.
        QTest::keyClick(window, Qt::Key_Left, Qt::ControlModifier);
        QCOMPARE(root->property("cursor").toInt(), 0);
        QCOMPARE(names(), QStringList({"item-0.txt", "item-2.txt"}));
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    void pluginTileShowsCursorFrame()
    {
        QTemporaryDir home;
        Backend backend(home.path());
        Theme theme(home.filePath("theme"));
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QmlTestHost host(&thumbnails);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("theme", &theme);
        host.setContextProperty("fileOps", &fileOps);
        host.setContextProperty("translator", &translator);

        QVERIFY2(host.loadData(R"(
            import QtQuick
            Window {
                width: 240; height: 240; visible: true
                property alias tileCurrent: tile.current
                property alias tileCursor: tile.cursor
                FileTile {
                    id: tile
                    objectName: "pluginTile"
                    anchors.fill: parent
                    index: 0; name: "peer"; path: "plugin:tailnet/peer"
                    isDir: false; kind: "item"; mime: ""; extension: "100.64.0.1"
                    itemCount: 0; icon: "file"; size: 0; modified: new Date(0)
                    selected: false; current: false; cursor: false
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/PluginTileCursorFrameTest.qml"), true),
                 qPrintable(host.lastError));

        auto *tile = host.root->findChild<QQuickItem *>("pluginTile");
        QVERIFY(tile);
        auto *frame = tile->findChild<QQuickItem *>("selectionFrame");
        QVERIFY(frame);
        QVERIFY(!frame->isVisible());

        // Keyboard cursor on an unselected plugin tile shows the thin accent frame.
        host.root->setProperty("tileCursor", true);
        QVERIFY(frame->isVisible());
        QCOMPARE(frame->width(), 82.0);
        QCOMPARE(frame->height(), 82.0);

        // Selecting the plugin tile clears cursor and hides the frame.
        host.root->setProperty("tileCurrent", true);
        host.root->setProperty("tileCursor", false);
        QVERIFY(!frame->isVisible());
        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    void pathBarSpacerAndSidebarFooterMargin()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto configEnv = envGuard("XDG_CONFIG_HOME", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        const QString shellPath = dir.filePath("omarchy/shell.toml");
        write(shellPath, "[font]\nbase-size = 12\n");

        Theme theme(dir.filePath("theme"));
        theme.followSystemFont();
        QCOMPARE(theme.textScale(), 1.0);

        Backend backend(dir.path());
        Places places(dir.path());
        FileOps fileOps;
        Plugins bundled("en", {}, dir.filePath("folio.conf"));
        Translator translator(dir.filePath("language"), dir.path());

        QmlTestHost host;
        host.setContextProperty("theme", &theme);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("backend", &backend);
        host.setContextProperty("places", &places);
        host.setContextProperty("fileOps", &fileOps);
        host.setContextProperty("plugins", &bundled);
        host.setContextProperty("chooser", static_cast<QObject *>(nullptr));

        QVERIFY2(host.loadData(R"qml(
            import QtQuick
            Window {
                width: 600; height: 500; visible: true
                property QtObject fakePane: QtObject {
                    property string viewMode: "columns"
                    property bool editingPath: false
                    property bool modalOpen: false
                    property var sortOrders: [{ mode: "name", label: "Name", glyph: "sort-name", tip: "Sorted by name" }]
                    property var currentSort: sortOrders[0]
                    property var paneBackend: backend
                    property var paneFileOps: fileOps
                    function cycleView() {}
                    function focusView() {}
                }
                PathBar {
                    id: bar
                    objectName: "bar"
                    width: 500
                    closable: false
                }
                Sidebar {
                    id: sidebar
                    objectName: "sidebar"
                    y: bar.height
                    width: 190
                    height: 400
                    pane: fakePane
                    target: backend
                }
            }
        )qml", QUrl("qrc:/FolioUI/PathBarSidebarLayoutTest.qml")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);

        auto *bar = window->findChild<QQuickItem *>("bar");
        auto *sidebar = window->findChild<QQuickItem *>("sidebar");
        QVERIFY(bar && sidebar);

        // 1. PathBar: no dead right-side spacer when closable is false; back/forward
        // sit flush against the right margin and crumbsFlick stretches right up to them.
        QQuickItem *crumbsFlick = findVisibleItem(bar, [](QQuickItem *it) {
            return it->inherits("QQuickFlickable");
        });
        QQuickItem *backBtn = bar->findChild<QQuickItem *>("backButton");
        QQuickItem *forwardBtn = bar->findChild<QQuickItem *>("forwardButton");
        QVERIFY(crumbsFlick && backBtn && forwardBtn);
        const qreal nonClosableRight = crumbsFlick->mapToItem(bar, QPointF(crumbsFlick->width(), 0)).x();
        QCOMPARE(forwardBtn->mapToItem(bar, QPointF(forwardBtn->width(), 0)).x(), bar->width() - 14.0);
        QVERIFY(backBtn->mapToItem(bar, QPointF(0, 0)).x() > nonClosableRight);

        bar->setProperty("closable", true);
        QQuickItem *closeBtn = findChildProp(bar, "glyph", QStringLiteral("close"));
        QVERIFY(closeBtn);
        QTRY_VERIFY(closeBtn->isVisible());
        QTRY_COMPARE(closeBtn->mapToItem(bar, QPointF(0, 0)).x()
                     - forwardBtn->mapToItem(bar, QPointF(forwardBtn->width(), 0)).x(), 22.0);
        const qreal closableRight = crumbsFlick->mapToItem(bar, QPointF(crumbsFlick->width(), 0)).x();
        QVERIFY(nonClosableRight > closableRight);

        bar->setProperty("closable", false);
        QTRY_COMPARE(forwardBtn->mapToItem(bar, QPointF(forwardBtn->width(), 0)).x(), bar->width() - 14.0);
        QTRY_COMPARE(crumbsFlick->mapToItem(bar, QPointF(crumbsFlick->width(), 0)).x(), nonClosableRight);

        // 2. Sidebar: flickable bottom margin binds directly to the footer ViewButtons height.
        QQuickItem *sidebarFlick = findVisibleItem(sidebar, [](QQuickItem *it) {
            return it->inherits("QQuickFlickable");
        });
        QQuickItem *buttons = findViewButtons(sidebar);
        QVERIFY(sidebarFlick && buttons);
        QCOMPARE(sidebar->height() - sidebarFlick->height(), buttons->implicitHeight() + 24.0);

        // Scaling textScale live updates ViewButtons and the sidebar's bottom margin together.
        const QString tmp = dir.filePath("shell.tmp");
        write(tmp, "[font]\nbase-size = 18\n");
        QCOMPARE(::rename(QFile::encodeName(tmp).constData(), QFile::encodeName(shellPath).constData()), 0);
        QTRY_COMPARE_WITH_TIMEOUT(theme.textScale(), 1.5, 2000);
        QCoreApplication::processEvents();
        QCOMPARE(buttons->implicitHeight(), 39.0);
        QCOMPARE(sidebar->height() - sidebarFlick->height(), buttons->implicitHeight() + 24.0);

        // Without a pane (footer unloaded), no bottom margin is reserved.
        sidebar->setProperty("pane", QVariant::fromValue(static_cast<QObject *>(nullptr)));
        QCoreApplication::processEvents();
        QCOMPARE(sidebarFlick->height(), sidebar->height());

        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
    }

    // The path bar's back and forward buttons go through the history, as
    // Alt+← and Alt+→ do, and are greyed out with nowhere to go.
    void pathBarBackAndForwardButtons()
    {
        {
            QTemporaryDir home;
            QVERIFY(QDir(home.path()).mkpath("one/two"));
            const auto configEnv = envGuard("XDG_CONFIG_HOME", home.path());
            QVERIFY(QDir(home.path()).mkpath("omarchy"));
            const QString shellPath = home.filePath("omarchy/shell.toml");
            write(shellPath, "[font]\nbase-size = 12\n");
            Backend backend(home.path());
            Theme theme(home.filePath("theme"));
            theme.followSystemFont();
            QCOMPARE(theme.textScale(), 1.0);
            Translator translator(home.filePath("language"), home.path());
            FileOps fileOps;

            QmlTestHost host;
            host.setContextProperty("fileOps", &fileOps);
            host.setContextProperty("theme", &theme);
            host.setContextProperty("translator", &translator);
            host.setContextProperty("backend", &backend);
            QVERIFY2(host.loadData(R"qml(
                import QtQuick
                Window {
                    width: 600; height: 200; visible: true
                    PathBar { objectName: "bar"; width: 600 }
                }
            )qml", QUrl("qrc:/FolioUI/PathBarHistoryTest.qml")), qPrintable(host.lastError));
            QQuickWindow *window = host.window;
            QVERIFY(window);
            auto *bar = window->findChild<QQuickItem *>("bar");
            auto *back = window->findChild<QQuickItem *>("backButton");
            auto *forward = window->findChild<QQuickItem *>("forwardButton");
            QQuickItem *crumbsFlick = findVisibleItem(bar, [](QQuickItem *it) {
                return it->inherits("QQuickFlickable");
            });
            QVERIFY(bar && back && forward && crumbsFlick);
            QVERIFY(back->mapToItem(bar, QPointF(0, 0)).x()
                    > crumbsFlick->mapToItem(bar, QPointF(crumbsFlick->width(), 0)).x());
            QVERIFY(forward->mapToItem(bar, QPointF(0, 0)).x()
                    > back->mapToItem(bar, QPointF(0, 0)).x());
            const auto click = [&](QQuickItem *button) {
                QTest::mouseClick(window, Qt::LeftButton, {},
                                  button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
            };

            backend.navigate(home.path());
            QVERIFY(!back->isEnabled());
            QVERIFY(!forward->isEnabled());
            backend.navigate(home.filePath("one"));
            backend.navigate(home.filePath("one/two"));
            QTRY_VERIFY(back->isEnabled());
            QVERIFY(!forward->isEnabled());

            // Clicking back while editing the path closes the text field first.
            QMetaObject::invokeMethod(bar, "editPath");
            QVERIFY(bar->property("editing").toBool());
            click(back);
            QTRY_COMPARE(backend.path(), home.filePath("one"));
            QVERIFY(!bar->property("editing").toBool());
            QVERIFY(forward->isEnabled());
            click(back);
            QTRY_COMPARE(backend.path(), home.path());
            QVERIFY(!back->isEnabled());
            click(forward);
            QTRY_COMPARE(backend.path(), home.filePath("one"));
            QVERIFY(back->isEnabled());

            // Narrow closable pane at 2x textScale hides back/forward so close stays inside the bar.
            bar->setProperty("closable", true);
            bar->setProperty("width", 200);
            QTRY_VERIFY(back->isVisible());
            const QString tmpShell = home.filePath("omarchy/shell.tmp");
            write(tmpShell, "[font]\nbase-size = 24\n");
            QCOMPARE(::rename(QFile::encodeName(tmpShell).constData(), QFile::encodeName(shellPath).constData()), 0);
            QTRY_COMPARE_WITH_TIMEOUT(theme.textScale(), 2.0, 2000);
            bar->setProperty("width", 169);
            QTRY_VERIFY(!back->isVisible());
            QVERIFY(!forward->isVisible());
            QQuickItem *closeBtn = findChildProp(bar, "glyph", QStringLiteral("close"));
            QVERIFY(closeBtn && closeBtn->isVisible());
            QTRY_COMPARE(closeBtn->width(), 72.0);
            QTRY_VERIFY(closeBtn->mapToItem(bar, QPointF(closeBtn->width(), 0)).x() <= bar->width());
            QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
        }

        // Clicking back in an inactive split pane activates that pane too.
        QTemporaryDir splitHome;
        QVERIFY(QDir(splitHome.path()).mkpath("sub"));
        write(splitHome.filePath("a.txt"), "a");
        FolioWindowFixture f(splitHome.path(), splitHome.path(), QStringLiteral("list"), QSize(1100, 640), 2, 200);
        QVERIFY(f.ready);
        f.rightBackend->navigate(splitHome.filePath("sub"));
        QTRY_COMPARE(f.rightBackend->path(), splitHome.filePath("sub"));
        QMetaObject::invokeMethod(f.leftPane, "focusView");
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.leftPane);

        auto *rightBack = f.rightPane->findChild<QQuickItem *>("backButton");
        QVERIFY(rightBack && rightBack->isVisible() && rightBack->isEnabled());
        clickItem(f.window, rightBack);
        QTRY_COMPARE(f.rightBackend->path(), splitHome.path());
        QTRY_COMPARE(f.window->property("activePane").value<QQuickItem *>(), f.rightPane);
    }

    void folioMenuWrapsAroundAtTopAndBottom()
    {
        Theme theme;
        Translator translator;
        FileOps fileOps;

        QmlTestHost host;
        host.setContextProperty("theme", &theme);
        host.setContextProperty("translator", &translator);
        host.setContextProperty("fileOps", &fileOps);

        QVERIFY2(host.loadData(R"qml(
            import QtQuick
            import QtQuick.Controls

            Window {
                width: 400; height: 300; visible: true
                property string picked: ""
                property alias menu: m
                FolioMenu {
                    id: m
                    FolioMenuItem { text: "Hidden First"; shown: false; onTriggered: picked = "hidden0" }
                    FolioMenuItem { text: "First"; onTriggered: picked = "first" }
                    MenuLine { }
                    FolioMenuItem { text: "Last"; onTriggered: picked = "last" }
                    FolioMenuItem { text: "Disabled Last"; enabled: false; onTriggered: picked = "disabled" }
                    FolioMenuItem { text: "Hidden Last"; shown: false; onTriggered: picked = "hidden5" }
                }
            }
        )qml", QUrl("qrc:/FolioUI/FolioMenuWrapTest.qml")), qPrintable(host.lastError));
        QQuickWindow *window = host.window;
        QVERIFY(window);
        QObject *menu = window->property("menu").value<QObject *>();
        QVERIFY(menu);

        // Up with nothing highlighted jumps straight to the last navigable entry,
        // skipping hidden/disabled entries at the end, and Return triggers it.
        QMetaObject::invokeMethod(menu, "open");
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("currentIndex").toInt(), -1);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(menu->property("currentIndex").toInt(), 3);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!menu->property("visible").toBool());
        QCOMPARE(window->property("picked").toString(), QStringLiteral("last"));

        // Down starts at First (1), Up wraps to Last (3), Down wraps back to First (1),
        // middle Down skips separator (2) to Last (3), and modified arrows don't wrap.
        window->setProperty("picked", QString());
        QMetaObject::invokeMethod(menu, "open");
        QTRY_VERIFY(menu->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(menu->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Up, Qt::ControlModifier);
        QCOMPARE(menu->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(menu->property("currentIndex").toInt(), 3);
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QCOMPARE(menu->property("currentIndex").toInt(), 3);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(menu->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(menu->property("currentIndex").toInt(), 3);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(menu->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!menu->property("visible").toBool());
        QCOMPARE(window->property("picked").toString(), QStringLiteral("first"));

        // Scrollable 40-row menu with a stationary pointer inside it: wrapping
        // from top to bottom scrolls row 39 into view without the pointer
        // stealing highlight onto a middle row before Return.
        QmlTestHost scrollHost;
        scrollHost.setContextProperty("theme", &theme);
        scrollHost.setContextProperty("translator", &translator);
        scrollHost.setContextProperty("fileOps", &fileOps);
        QVERIFY2(scrollHost.loadData(R"qml(
            import QtQuick
            import QtQuick.Controls

            Window {
                width: 400; height: 240; visible: true
                property int picked: -1
                property alias menu: m
                FolioMenu {
                    id: m
                    height: 180
                    Repeater {
                        model: 40
                        FolioMenuItem {
                            required property int index
                            text: "Item " + index
                            onTriggered: picked = index
                        }
                    }
                }
            }
        )qml", QUrl("qrc:/FolioUI/FolioMenuScrollWrapTest.qml")), qPrintable(scrollHost.lastError));
        QQuickWindow *sw = scrollHost.window;
        QObject *sm = sw->property("menu").value<QObject *>();
        QVERIFY(sw && sm);
        QMetaObject::invokeMethod(sm, "open");
        QTRY_VERIFY(sm->property("visible").toBool());
        QTest::mouseMove(sw, QPoint(80, 60));
        QTRY_COMPARE(sm->property("currentIndex").toInt(), 1);
        QTest::keyClick(sw, Qt::Key_Up);
        QCOMPARE(sm->property("currentIndex").toInt(), 0);
        QTest::keyClick(sw, Qt::Key_Up);
        QCoreApplication::processEvents();
        QCOMPARE(sm->property("currentIndex").toInt(), 39);
        QTest::keyClick(sw, Qt::Key_Return);
        QTRY_VERIFY(!sm->property("visible").toBool());
        QCOMPARE(sw->property("picked").toInt(), 39);

        QVERIFY2(host.warnings.isEmpty(), qPrintable(host.warnings.join("\n")));
        QVERIFY2(scrollHost.warnings.isEmpty(), qPrintable(scrollHost.warnings.join("\n")));
    }

    void columnsStayStationaryOnClicksAndEmptySpaceDeselect_data()
    {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("ltr") << false;
        QTest::newRow("rtl") << true;
    }

    void columnsStayStationaryOnClicksAndEmptySpaceDeselect()
    {
        QFETCH(bool, mirrored);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString dirA = home.filePath("a");
        const QString dirB = home.filePath("a/b");
        const QString dirC = home.filePath("a/b/c");
        QVERIFY(QDir(home.path()).mkpath("a/b/c/sub"));
        write(home.filePath("a/in-a.txt"), "a");
        write(home.filePath("a/b/note.txt"), "hello");
        write(home.filePath("a/b/c/leaf.txt"), "leaf");

        Backend backend(home.path());
        backend.navigate(dirB);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);

        QTemporaryDir cfgDir;
        const auto configEnv = envGuard("XDG_CONFIG_HOME", cfgDir.path());
        QDir(cfgDir.path()).mkpath("omarchy");
        const QString shellPath = cfgDir.filePath("omarchy/shell.toml");
        write(shellPath, "[font]\nbase-size = 12\n");
        Theme theme(home.filePath("theme"));
        theme.followSystemFont();
        QCOMPARE(theme.textScale(), 1.0);
        FileOps fileOps;
        Translator translator(home.filePath("language"), home.path());
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", home.path()}});
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                id: win
                property bool mirrored
                width: 769; height: 500; visible: true
                property alias cursor: columns.currentIndex
                QtObject {
                    id: mockPane
                    readonly property var current: columns.selected
                    readonly property bool inTrash: false
                    readonly property int currentIndex: columns.currentIndex
                    readonly property var paneBackend: backend
                    readonly property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [] }
                        function defaultAppName() { return "" }
                    }
                }
                Item {
                    anchors.fill: parent
                    LayoutMirroring.enabled: win.mirrored
                    LayoutMirroring.childrenInherit: true
                    FolderColumns {
                        id: columns
                        objectName: "columns"
                        anchors.fill: parent
                        detailsPane: mockPane
                    }
                }
                Connections {
                    target: backend.folder
                    function onLoaded() {
                        const pending = backend.takeSelection()
                        if (pending)
                            columns.select(backend.folder.indexOf(pending), false)
                    }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnsStationaryTest.qml"));
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{"mirrored", mirrored}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *columns = window->findChild<QQuickItem *>("columns");
        QVERIFY(columns);

        const auto findList = [&](const QString &path) -> QQuickItem * {
            QQuickItem *found = nullptr;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (found)
                    return;
                if (item->inherits("QQuickListView")) {
                    auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                    if (model && model->path() == path) {
                        found = item;
                        return;
                    }
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(columns);
            return found;
        };
        const auto findRow = [&](QQuickItem *list, const QString &path) -> QQuickItem * {
            return findVisibleItem(list, [&](QQuickItem *item) {
                return item->property("path").toString() == path && item->height() > 0;
            });
        };
        const auto xInColumns = [&](QQuickItem *item) {
            return item->mapToItem(columns, QPointF(0, 0)).x();
        };
        const auto detailsItem = [&]() -> QQuickItem * {
            return columns->property("details").value<QQuickItem *>();
        };

        // 1. Half-screen tiled viewport (769 px): alternating between folder,
        // file, and clicking empty space below the rows must keep `here`
        // completely stationary (never jumping sideways or sliding ancestors in).
        QQuickItem *here = findList(dirB);
        QVERIFY(here);
        QQuickItem *folderRow = nullptr;
        QQuickItem *fileRow = nullptr;
        QTRY_VERIFY((folderRow = findRow(here, dirC)) != nullptr);
        QTRY_VERIFY((fileRow = findRow(here, home.filePath("a/b/note.txt"))) != nullptr);

        clickItem(window, folderRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirC}));
        QTRY_VERIFY(!detailsItem());
        const qreal anchoredX = xInColumns(here);

        clickItem(window, fileRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a/b/note.txt")}));
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QCOMPARE(xInColumns(here), anchoredX);

        clickItem(window, folderRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirC}));
        QTRY_VERIFY(!detailsItem());
        QCOMPARE(xInColumns(here), anchoredX);

        // Clicking empty space below the files deselects without acting like a
        // back button (no horizontal shift, ancestor stays off-screen).
        const QPoint emptyPt = here->mapToScene(QPointF(here->width() / 2, here->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, emptyPt);
        QTRY_COMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(backend.folder()->selectedCount(), 0);
        QCOMPARE(backend.path(), dirB);
        QTRY_VERIFY(!detailsItem());
        QCOMPARE(xInColumns(here), anchoredX);

        // Clicking a file again from empty selection also keeps `here` still.
        clickItem(window, fileRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a/b/note.txt")}));
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QCOMPARE(xInColumns(here), anchoredX);

        // 2. Wide viewport (1089 px) 3 levels deep (home/a/b/c): `home` is
        // scrolled past so `a`, `b`, `c` + right slot fit cleanly. Alternating
        // folder/file/empty space in `c` keeps `c` still, and clicking a file
        // in visible ancestor `a` keeps `a` where it was clicked.
        window->resize(1089, 500);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        QQuickItem *cSubRow = nullptr;
        QQuickItem *cLeafRow = nullptr;
        QTRY_VERIFY((cSubRow = findRow(here, home.filePath("a/b/c/sub"))) != nullptr);
        QTRY_VERIFY((cLeafRow = findRow(here, home.filePath("a/b/c/leaf.txt"))) != nullptr);

        clickItem(window, cSubRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a/b/c/sub")}));
        const qreal deepX = xInColumns(here);

        clickItem(window, cLeafRow);
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QCOMPARE(xInColumns(here), deepX);

        const QPoint deepEmptyPt = here->mapToScene(QPointF(here->width() / 2, here->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, deepEmptyPt);
        QTRY_COMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(backend.folder()->selectedCount(), 0);
        QCOMPARE(xInColumns(here), deepX);

        // Clicking `in-a.txt` in visible ancestor `a` keeps `a` at the same x
        // instead of sliding `home` back in, and PreviewPane fills the full
        // remaining width edge-to-edge (no blank gap).
        QQuickItem *ancA = nullptr;
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QQuickItem *inARow = nullptr;
        QTRY_VERIFY((inARow = findRow(ancA, home.filePath("a/in-a.txt"))) != nullptr);
        const qreal ancAX = xInColumns(ancA);
        clickItem(window, inARow);
        QTRY_COMPARE(backend.path(), dirA);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({home.filePath("a/in-a.txt")}));
        QTRY_VERIFY((here = findList(dirA)) != nullptr);
        QCOMPARE(xInColumns(here), ancAX);
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        QCOMPARE(detailsItem()->width(), 1089.0 - 261.0);

        // 3. Scroll-left, scroll-right, then empty-space deselect keeps `here` still,
        // and a horizontal wheel notch toward older ancestors after deselecting
        // animates cleanly without KineticScroll stopping early (LTR and RTL).
        window->resize(769, 500);
        backend.navigate(dirB);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        QTRY_VERIFY((here = findList(dirB)) != nullptr);
        QQuickItem *flick = findVisibleItem(columns, [](QQuickItem *item) {
            return item->property("contentX").isValid() && item->property("contentWidth").isValid()
                   && !item->inherits("QQuickListView");
        });
        QVERIFY(flick);
        QTRY_VERIFY((fileRow = findRow(here, home.filePath("a/b/note.txt"))) != nullptr);
        clickItem(window, fileRow);
        QTRY_VERIFY(detailsItem() && detailsItem()->isVisible());
        const qreal beforeScrollX = xInColumns(here);

        // Scroll left toward oldest ancestor, then back right to `here`, then deselect.
        const qreal oldestX = mirrored ? flick->property("contentWidth").toReal() - flick->width() : 0.0;
        const qreal newestX = mirrored ? 0.0 : flick->property("contentWidth").toReal() - flick->width();
        flick->setProperty("contentX", oldestX);
        QCoreApplication::processEvents();
        flick->setProperty("contentX", newestX);
        QCoreApplication::processEvents();
        const QPoint emptyPt2 = here->mapToScene(QPointF(here->width() / 2, here->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, emptyPt2);
        QTRY_COMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(xInColumns(here), beforeScrollX);

        // Wheel scroll toward older ancestors after deselecting moves at least one
        // notch's distance (~120 px) instead of being cancelled on frame 1 in RTL.
        const qreal startContentX = flick->property("contentX").toReal();
        const QPointF wheelPos(columns->width() / 2, columns->height() / 2);
        const QPoint angleDelta = mirrored ? QPoint(-120, 0) : QPoint(120, 0);
        QWheelEvent wheel(wheelPos, window->mapToGlobal(wheelPos), QPoint(), angleDelta,
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &wheel);
        QTRY_VERIFY2(qAbs(flick->property("contentX").toReal() - startContentX) >= 80.0,
                     qPrintable(QString("wheel moved only %1 px").arg(qAbs(flick->property("contentX").toReal() - startContentX))));

        // 4. Live textScale increase widens ancestors and keeps `here` fully visible.
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        write(shellPath, "[font]\nbase-size = 18\n");
        QTRY_COMPARE_WITH_TIMEOUT(theme.textScale(), 1.5, 2000);
        QTRY_VERIFY2(xInColumns(here) >= -0.5 && xInColumns(here) + here->width() <= columns->width() + 0.5,
                     qPrintable(QString("scaled: here=[%1,%2] in [0,%3]")
                                    .arg(xInColumns(here)).arg(xInColumns(here) + here->width()).arg(columns->width())));
    }

    void columnAncestorFolderAndEmptySpaceClicks_data()
    {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("ltr") << false;
        QTest::newRow("rtl") << true;
    }

    void columnAncestorFolderAndEmptySpaceClicks()
    {
        QFETCH(bool, mirrored);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString dirA = home.filePath("a");
        const QString dirB = home.filePath("a/b");
        const QString dirC = home.filePath("a/b/c");
        const QString dirSub = home.filePath("a/b/c/sub");
        const QString dirEmpty = home.filePath("a/b/c/empty");
        QVERIFY(QDir().mkpath(dirSub));
        QVERIFY(QDir().mkpath(dirEmpty));
        write(home.filePath("root.txt"), "r");
        write(home.filePath("a/in-a.txt"), "a");
        write(home.filePath("a/b/note.txt"), "b");
        write(home.filePath("a/b/c/leaf.txt"), "c");
        write(home.filePath("a/b/c/sub/deep.txt"), "d");

        Theme theme(home.filePath("theme"));
        Translator translator(home.filePath("language"), home.path());
        FileOps fileOps;
        Thumbnails thumbnails(home.filePath("cache"), {home.filePath("none")});
        Backend backend(home.path());
        backend.setFileOps(&fileOps);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);

        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("places", QVariantMap{{"devices", QVariantList()}, {"home", home.path()}});
        engine.rootContext()->setContextProperty("plugins", QVariantMap{{"views", QVariantMap{}}});
        engine.rootContext()->setContextProperty("chooser", static_cast<QObject *>(nullptr));
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Window {
                id: win
                width: 1089
                height: 500
                visible: true
                property bool mirrored: false
                property bool cursorLetGo: false
                property string loadedPath: ""
                readonly property int cursor: columns.currentIndex
                QtObject {
                    id: mockPane
                    readonly property var paneBackend: backend
                    readonly property var current: columns.selected
                    readonly property bool inTrash: false
                    readonly property bool inView: false
                    readonly property var paneFileOps: QtObject {
                        signal modesChanged(var paths)
                        function appsFor() { return [] }
                        function defaultAppName() { return "" }
                    }
                }
                Item {
                    anchors.fill: parent
                    LayoutMirroring.enabled: win.mirrored
                    LayoutMirroring.childrenInherit: true
                    FolderColumns {
                        id: columns
                        objectName: "columns"
                        anchors.fill: parent
                        detailsPane: mockPane
                        onCursorLetGo: win.cursorLetGo = true
                    }
                }
                Connections {
                    target: backend.folder
                    function onLoaded() {
                        const leaveUnselected = backend.leaveUnselected()
                        const pending = backend.takeSelection()
                        const same = backend.folder.path === win.loadedPath
                        win.loadedPath = backend.folder.path
                        if (pending || !same)
                            win.cursorLetGo = false
                        if (leaveUnselected && !same) {
                            backend.folder.selectOnly(-1)
                            columns.letGo()
                        } else if (pending) {
                            columns.select(backend.folder.indexOf(pending), false)
                        } else if (!same) {
                            columns.select(-1, false)
                        } else if (!win.cursorLetGo) {
                            columns.select(Math.min(columns.currentIndex, backend.folder.count - 1), true)
                        }
                    }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/ColumnClicksTest.qml"));
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{"mirrored", mirrored}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *columns = window->findChild<QQuickItem *>("columns");
        QVERIFY(columns);

        const auto findList = [&](const QString &path) -> QQuickItem * {
            QQuickItem *found = nullptr;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                if (found)
                    return;
                if (item->inherits("QQuickListView") && item->isVisible()) {
                    auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                    if (model && model->path() == path) {
                        found = item;
                        return;
                    }
                }
                for (QQuickItem *child : item->childItems())
                    walk(child);
            };
            walk(columns);
            return found;
        };
        const auto findRow = [&](QQuickItem *list, const QString &path) -> QQuickItem * {
            return findVisibleItem(list, [&](QQuickItem *item) {
                return item->property("path").toString() == path && item->height() > 0;
            });
        };
        const auto xInColumns = [&](QQuickItem *item) {
            return item->mapToItem(columns, QPointF(0, 0)).x();
        };
        const auto detailsItem = [&]() -> QQuickItem * {
            return columns->property("details").value<QQuickItem *>();
        };

        // 1. Single-clicking a folder in an ancestor column selects it there
        // and opens its contents in `inside` (nothing selected, no cascade),
        // keeping that ancestor column stationary in both LTR and RTL.
        QQuickItem *ancA = nullptr;
        QQuickItem *ancB = nullptr;
        QQuickItem *here = nullptr;
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QTRY_VERIFY((ancB = findList(dirB)) != nullptr);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        QQuickItem *bInA = nullptr;
        QTRY_VERIFY((bInA = findRow(ancA, dirB)) != nullptr);
        const qreal ancAX = xInColumns(ancA);

        clickItem(window, bInA);
        QTRY_COMPARE(backend.path(), dirA);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirB}));
        QTRY_VERIFY((here = findList(dirA)) != nullptr);
        QCOMPARE(xInColumns(here), ancAX);
        QQuickItem *insideB = nullptr;
        QTRY_VERIFY((insideB = findList(dirB)) != nullptr);
        QVERIFY(!detailsItem());
        QVERIFY(!findList(dirC));

        // 2. Clicking empty space below the rows in `inside` focuses `dirB`
        // with no selection, keeps it stationary, and stays unselected after an explicit reload.
        const qreal insideBX = xInColumns(insideB);
        const QPoint insideEmpty = insideB->mapToScene(QPointF(insideB->width() / 2, insideB->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, insideEmpty);
        QTRY_COMPARE(backend.path(), dirB);
        QTRY_VERIFY(!backend.folder()->loading());
        QTRY_COMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(backend.folder()->selectedCount(), 0);
        QTRY_VERIFY((here = findList(dirB)) != nullptr);
        QCOMPARE(xInColumns(here), insideBX);
        QVERIFY(!findList(dirC));
        QVERIFY(!detailsItem());
        {
            QSignalSpy reloaded(backend.folder(), &FolderModel::loaded);
            backend.folder()->reload();
            QTRY_VERIFY(!reloaded.isEmpty());
            QTRY_VERIFY(!backend.folder()->loading());
            QCOMPARE(root->property("cursor").toInt(), -1);
            QCOMPARE(backend.folder()->selectedCount(), 0);
        }

        // 3. Double-clicking a folder in `inside` selects it then enters it (row 0 selected).
        QQuickItem *cRow = nullptr;
        QTRY_VERIFY((cRow = findRow(here, dirC)) != nullptr);
        clickItem(window, cRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirC}));
        QQuickItem *insideC = nullptr;
        QTRY_VERIFY((insideC = findList(dirC)) != nullptr);
        QQuickItem *subInC = nullptr;
        QTRY_VERIFY((subInC = findRow(insideC, dirSub)) != nullptr);
        const QPoint subCenter = subInC->mapToScene(QPointF(subInC->width() / 2, subInC->height() / 2)).toPoint();
        QTest::mouseDClick(window, Qt::LeftButton, {}, subCenter);
        QTRY_COMPARE(backend.path(), dirSub);
        QTRY_COMPARE(backend.folder()->rowCount(), 1);
        QTRY_COMPARE(root->property("cursor").toInt(), 0);

        // 4. Clicking empty space in an ancestor column (even when contentWidth
        // shrinks during navigation in RTL) focuses that ancestor with no
        // selection and keeps it stationary in both LTR and RTL.
        window->resize(769, 500);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        QQuickItem *subInHere = nullptr;
        QTRY_VERIFY((subInHere = findRow(here, dirSub)) != nullptr);
        clickItem(window, subInHere);
        QTRY_VERIFY(findList(dirSub) != nullptr);
        // Scroll so `ancA` sits at the leading edge while `row.width` (5 cols,
        // ~1304 px) exceeds `from + flick.width` (~1030 px), forcing
        // `contentWidth` to shrink when clicking empty space in `ancA`.
        QQuickItem *flick = findVisibleItem(columns, [](QQuickItem *item) {
            return item->property("contentX").isValid() && item->property("contentWidth").isValid()
                   && !item->inherits("QQuickListView");
        });
        QVERIFY(flick);
        const qreal ancAFrom = 261.0;
        const qreal most = qMax(0.0, flick->property("contentWidth").toReal() - flick->width());
        flick->setProperty("contentX", mirrored ? most - ancAFrom : ancAFrom);
        QCoreApplication::processEvents();
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        const qreal ancAXDeep = xInColumns(ancA);
        QVERIFY(ancAXDeep >= 0.0 && ancAXDeep + ancA->width() <= columns->width());
        const QPoint ancAEmpty = ancA->mapToScene(QPointF(ancA->width() / 2, ancA->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, ancAEmpty);
        QTRY_COMPARE(backend.path(), dirA);
        QTRY_VERIFY(!backend.folder()->loading());
        QTRY_COMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(backend.folder()->selectedCount(), 0);
        QTRY_VERIFY((here = findList(dirA)) != nullptr);
        QCOMPARE(xInColumns(here), ancAXDeep);
        QVERIFY(!findList(dirB));
        QVERIFY(!findList(dirC));
        QVERIFY(!detailsItem());

        // 5. Double-clicking a folder in an ancestor column selects then enters it.
        window->resize(1089, 500);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QTRY_VERIFY((bInA = findRow(ancA, dirB)) != nullptr);
        const QPoint bCenter = bInA->mapToScene(QPointF(bInA->width() / 2, bInA->height() / 2)).toPoint();
        QTest::mouseDClick(window, Qt::LeftButton, {}, bCenter);
        QTRY_COMPARE(backend.path(), dirB);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        QTRY_COMPARE(root->property("cursor").toInt(), 0);

        // 6. Clicking empty space in an empty `inside` column focuses that empty folder.
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        QQuickItem *emptyRow = nullptr;
        QTRY_VERIFY((emptyRow = findRow(here, dirEmpty)) != nullptr);
        clickItem(window, emptyRow);
        QQuickItem *insideEmptyCol = nullptr;
        QTRY_VERIFY((insideEmptyCol = findList(dirEmpty)) != nullptr);
        const qreal emptyColX = xInColumns(insideEmptyCol);
        const QPoint emptyColPt = insideEmptyCol->mapToScene(QPointF(insideEmptyCol->width() / 2, insideEmptyCol->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, emptyColPt);
        QTRY_COMPARE(backend.path(), dirEmpty);
        QTRY_VERIFY(!backend.folder()->loading());
        QCOMPARE(root->property("cursor").toInt(), -1);
        QCOMPARE(backend.folder()->selectedCount(), 0);
        QTRY_VERIFY((here = findList(dirEmpty)) != nullptr);
        QCOMPARE(xInColumns(here), emptyColX);

        // 7. No-op navigate(samePath, false) must not leak leaveUnselected to a later navigate().
        backend.navigate(dirEmpty, false);
        QVERIFY(!backend.leaveUnselected());
        backend.navigate(dirB);
        QTRY_COMPARE(backend.path(), dirB);
        QTRY_COMPARE(root->property("cursor").toInt(), 0);

        // 8. Two clicks at opposite ends of a promoted row within the double-click
        // interval must NOT open the folder (must respect mouseDoubleClickDistance).
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QTRY_VERIFY((bInA = findRow(ancA, dirB)) != nullptr);
        const QPoint bLeft = bInA->mapToScene(QPointF(20, bInA->height() / 2)).toPoint();
        const QPoint bRight = bInA->mapToScene(QPointF(bInA->width() - 20, bInA->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, bLeft);
        QTRY_COMPARE(backend.path(), dirA);
        QTest::mouseClick(window, Qt::LeftButton, {}, bRight);
        QCoreApplication::processEvents();
        QCOMPARE(backend.path(), dirA);
        QCOMPARE(backend.folder()->selectedPaths(), QStringList({dirB}));

        // 9. Dragging that starts on empty space in `inside` must NOT navigate.
        QTRY_VERIFY((insideB = findList(dirB)) != nullptr);
        const QPoint dragStart = insideB->mapToScene(QPointF(insideB->width() / 2, insideB->height() - 40)).toPoint();
        const QPoint dragEnd = insideB->mapToScene(QPointF(insideB->width() / 2, insideB->height() - 120)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, {}, dragStart);
        QTest::mouseMove(window, dragEnd);
        QTest::mouseRelease(window, Qt::LeftButton, {}, dragEnd);
        QCoreApplication::processEvents();
        QCOMPARE(backend.path(), dirA);
        QCOMPARE(backend.folder()->selectedPaths(), QStringList({dirB}));

        // 10. Double-clicking an ancestor folder when Tap 1 scrolls horizontally
        // to reveal `inside` (narrow viewport) still opens that folder instead
        // of selecting a child row that scrolled under the pointer.
        window->resize(560, 500);
        QTRY_COMPARE(flick->width(), 560.0);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        // Scroll so `ancA` sits on the trailing half of the narrow viewport where
        // promoting it + revealing `inside` (`dirB`) has to scroll `ancA` toward
        // the leading edge, moving `inside` under the pointer's screen position.
        const qreal shiftedFrom = 0.0;
        const qreal narrowMost = qMax(0.0, flick->property("contentWidth").toReal() - flick->width());
        flick->setProperty("contentX", mirrored ? narrowMost - shiftedFrom : shiftedFrom);
        QCoreApplication::processEvents();
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QTRY_VERIFY((bInA = findRow(ancA, dirB)) != nullptr);
        const QPoint shiftedCenter = bInA->mapToScene(QPointF(bInA->width() / 2, bInA->height() / 2)).toPoint();
        QVERIFY(shiftedCenter.x() >= 0 && shiftedCenter.x() < 560);
        QTest::mouseDClick(window, Qt::LeftButton, {}, shiftedCenter);
        QTRY_COMPARE(backend.path(), dirB);
        QTRY_COMPARE(root->property("cursor").toInt(), 0);

        // 11. Clicking empty space in a column whose folder was removed on disk
        // preserves the current folder and selection.
        window->resize(1089, 500);
        QTRY_COMPARE(flick->width(), 1089.0);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 3);
        QTRY_VERIFY((here = findList(dirC)) != nullptr);
        QTRY_VERIFY((emptyRow = findRow(here, dirEmpty)) != nullptr);
        clickItem(window, emptyRow);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirEmpty}));
        QTRY_VERIFY((insideEmptyCol = findList(dirEmpty)) != nullptr);
        QVERIFY(QDir(dirEmpty).removeRecursively());
        const QPoint gonePt = insideEmptyCol->mapToScene(QPointF(insideEmptyCol->width() / 2, insideEmptyCol->height() - 40)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, gonePt);
        QCoreApplication::processEvents();
        QCOMPARE(backend.path(), dirC);
        QCOMPARE(backend.folder()->selectedPaths(), QStringList({dirEmpty}));

        // 12. User scrolling after promoting an ancestor item cancels any pending
        // cross-column double-click so a click at the same spot does not open it.
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        QTRY_VERIFY((ancA = findList(dirA)) != nullptr);
        QTRY_VERIFY((bInA = findRow(ancA, dirB)) != nullptr);
        const QPoint bSpot = bInA->mapToScene(QPointF(bInA->width() / 2, bInA->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, bSpot);
        QTRY_COMPARE(backend.path(), dirA);
        QTRY_VERIFY((here = findList(dirA)) != nullptr);
        here->setProperty("contentY", 10.0);
        QCoreApplication::processEvents();
        QTest::mouseClick(window, Qt::LeftButton, {}, bSpot);
        QCoreApplication::processEvents();
        QCOMPARE(backend.path(), dirA);

        // 13. Double-clicking an ancestor folder when promotion exposes blank
        // viewport space under the pointer still opens that folder.
        window->resize(700, 500);
        QTRY_COMPARE(flick->width(), 700.0);
        backend.navigate(dirC);
        QTRY_COMPARE(backend.folder()->rowCount(), 2);
        const qreal wideMost = qMax(0.0, flick->property("contentWidth").toReal() - flick->width());
        flick->setProperty("contentX", mirrored ? wideMost : 0.0);
        QCoreApplication::processEvents();
        QTRY_VERIFY((ancB = findList(dirB)) != nullptr);
        QQuickItem *cInB = nullptr;
        QTRY_VERIFY((cInB = findRow(ancB, dirC)) != nullptr);
        // Click the visible leading slice of `ancB` (around x ~ 562 in a 700 px
        // viewport); promoting `ancB` moves `ancB` + `inside` to [0, 521], exposing
        // blank viewport space at x ~ 562 for the second tap.
        const qreal cInBLocalX = mirrored ? cInB->width() - 40.0 : 40.0;
        const QPoint blankTapPt = cInB->mapToScene(QPointF(cInBLocalX, cInB->height() / 2)).toPoint();
        QVERIFY(blankTapPt.x() >= 0 && blankTapPt.x() < 700);
        // Send the two taps separately so we verify Tap 1 actually promoted `dirB`
        // and shifted `row` away from `blankTapPt` into blank viewport space.
        QTest::mouseClick(window, Qt::LeftButton, {}, blankTapPt);
        QTRY_COMPARE(backend.path(), dirB);
        QTRY_COMPARE(backend.folder()->selectedPaths(), QStringList({dirC}));
        QTRY_VERIFY((here = findList(dirB)) != nullptr);
        QTRY_VERIFY((insideC = findList(dirC)) != nullptr);
        const qreal hereMinX = xInColumns(here);
        const qreal hereMaxX = hereMinX + here->width();
        const qreal insideMinX = xInColumns(insideC);
        const qreal insideMaxX = insideMinX + insideC->width();
        QVERIFY(blankTapPt.x() < qMin(hereMinX, insideMinX) || blankTapPt.x() >= qMax(hereMaxX, insideMaxX));
        QTest::mouseClick(window, Qt::LeftButton, {}, blankTapPt);
        QTRY_COMPARE(backend.path(), dirC);
        QTRY_COMPARE(root->property("cursor").toInt(), 0);

        // 14. Same-folder showFolder() clears any queued pending item selection.
        backend.expectSelection(QStringLiteral("leaf.txt"));
        backend.showFolder(dirC);
        QCOMPARE(backend.takeSelection(), QString());

        // 15. Placing the promoted item itself (even when positioning scrolls
        // `here.contentY`) preserves a pending double-click, while selecting a
        // different item cancels it.
        const QString dirTall = home.filePath("tall");
        const QString dirTallTarget = home.filePath("tall/z-target");
        QVERIFY(QDir().mkpath(dirTallTarget));
        for (int i = 0; i < 25; ++i)
            write(home.filePath(QString("tall/file-%1.txt").arg(i, 2, 10, QLatin1Char('0'))), "x");
        window->resize(1089, 320);
        QTRY_COMPARE(flick->width(), 1089.0);
        backend.navigate(dirTallTarget);
        QTRY_VERIFY((here = findList(dirTallTarget)) != nullptr);
        QQuickItem *ancTall = nullptr;
        QTRY_VERIFY((ancTall = findList(dirTall)) != nullptr);
        QQuickItem *targetInTall = nullptr;
        QTRY_VERIFY((targetInTall = findRow(ancTall, dirTallTarget)) != nullptr);
        const QPoint targetSpot = targetInTall->mapToScene(QPointF(targetInTall->width() / 2, targetInTall->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, targetSpot);
        QTRY_COMPARE(backend.path(), dirTall);
        QTRY_VERIFY((here = findList(dirTall)) != nullptr);
        // Simulate an async load finishing and placing the promoted row (row 25),
        // which scrolls `here.contentY` from 0 to bring the bottom row into view.
        here->setProperty("contentY", 0.0);
        // Re-arm lastPickedPath/Pos as pickItem() had before the async load resolved.
        columns->setProperty("lastPickedPath", dirTallTarget);
        columns->setProperty("lastPickedPos", QPointF(targetSpot));
        QMetaObject::invokeMethod(columns, "select", Q_ARG(QVariant, backend.folder()->indexOf("z-target")), Q_ARG(QVariant, false));
        QVERIFY(here->property("contentY").toReal() > 0.0);
        QCOMPARE(columns->property("lastPickedPath").toString(), dirTallTarget);

        // Selecting a different item (e.g. from an unrelated file op completing)
        // must cancel the pending double-click.
        QMetaObject::invokeMethod(columns, "select", Q_ARG(QVariant, 0), Q_ARG(QVariant, false));
        QCOMPARE(columns->property("lastPickedPath").toString(), QString());
    }

    void columnsPreviewColumnDragSelect()
    {
        QTemporaryDir home, state;
        QVERIFY(home.isValid() && state.isValid());
        // Put `sub` on row 2 so its row index in `home` collides with `c.txt`
        // (row 2) inside `sub`, catching any stale Shift-selection anchor reuse.
        QVERIFY(QDir().mkpath(home.filePath("00_first")));
        QVERIFY(QDir().mkpath(home.filePath("01_second")));
        const QString sub = home.filePath("sub");
        QVERIFY(QDir().mkpath(sub));
        for (const char *name : {"a.txt", "b.txt", "c.txt", "d.txt"})
            write(sub + "/" + name, name);

        Translator translator;
        Theme theme(state.filePath("theme"));
        Places places(home.path());
        Plugins plugins("en", {}, state.filePath("folio.conf"));
        Thumbnails thumbnails(state.filePath("cache"), {state.filePath("none")});

        QQmlEngine engine;
        engine.addImageProvider("thumb", new ThumbnailProvider(&thumbnails));
        engine.addImageProvider("plugin-icon", new PluginIconProvider);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("places", &places);
        engine.rootContext()->setContextProperty("plugins", &plugins);
        Windows windows(&engine, &plugins, &places);
        Backend *backend = windows.open(home.path());
        QVERIFY(backend);
        auto *window = qobject_cast<QQuickWindow *>(QGuiApplication::topLevelWindows().last());
        QVERIFY(window);
        const auto close = qScopeGuard([&] { closeAndFlush(window); });
        window->setProperty("viewMode", "columns");
        window->resize(900, 500);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowFocused(window));
        QTRY_VERIFY(window->property("settled").toBool());

        QTRY_COMPARE(backend->folder()->rowCount(), 3);
        // Move cursor to `sub` (row 2) so `home`'s Shift-selection anchor is 2.
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(backend->folder()->selectedPaths(), QStringList({sub}));

        auto *pane = window->property("activePane").value<QQuickItem *>();
        QVERIFY(pane);
        const auto findList = [&](const QString &path) -> QQuickItem * {
            for (QQuickItem *item : pane->findChildren<QQuickItem *>()) {
                if (!item->inherits("QQuickListView") || !item->isVisible())
                    continue;
                const auto *model = qobject_cast<FolderModel *>(item->property("model").value<QObject *>());
                if (model && model->path() == path)
                    return item;
            }
            return nullptr;
        };

        // Preview column (`inside`) lists `sub`'s 4 files.
        QQuickItem *inside = nullptr;
        QTRY_VERIFY((inside = findList(sub)) != nullptr);
        auto *insideModel = qobject_cast<FolderModel *>(inside->property("model").value<QObject *>());
        QVERIFY(insideModel);
        QTRY_COMPARE(insideModel->rowCount(), 4);

        // Drag a rubber band diagonally from empty space below `d.txt` upward across `d.txt`, `c.txt`, and `b.txt`.
        const qreal rowH = inside->property("contentHeight").toReal() / 4.0;
        QVERIFY(rowH > 0.0);
        const QPoint startPt = inside->mapToScene(QPointF(inside->width() * 0.85, rowH * 4.5)).toPoint();
        const QPoint endPt = inside->mapToScene(QPointF(inside->width() * 0.15, rowH * 1.5)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, {}, startPt);
        for (int step = 1; step <= 8; ++step) {
            const QPoint pt(startPt.x() + (endPt.x() - startPt.x()) * step / 8,
                            startPt.y() + (endPt.y() - startPt.y()) * step / 8);
            QTest::mouseMove(window, pt);
        }
        // Live selection inside the preview column while dragging.
        QTRY_COMPARE(insideModel->selectedPaths(), QStringList({sub + "/b.txt", sub + "/c.txt", sub + "/d.txt"}));
        QTest::mouseRelease(window, Qt::LeftButton, {}, endPt);

        // Releasing enters `sub` and keeps the rubber-banded items selected (#333),
        // with the cursor and range anchor on the first selected item (`b.txt`, row 1),
        // not row 0 and not the parent's reused anchor row 2 (`c.txt`).
        QTRY_COMPARE(backend->path(), sub);
        QTRY_COMPARE(backend->folder()->selectedPaths(), QStringList({sub + "/b.txt", sub + "/c.txt", sub + "/d.txt"}));
        QCOMPARE(pane->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTRY_COMPARE(backend->folder()->selectedPaths(), QStringList({sub + "/b.txt", sub + "/c.txt"}));

        // Go back to `home` on `sub`: an empty drag in `inside` must stay on
        // `home` and keep keyboard focus in the active column (`here`).
        backend->showItem(sub);
        QTRY_COMPARE(backend->path(), home.path());
        QTRY_COMPARE(backend->folder()->selectedPaths(), QStringList({sub}));
        QTRY_VERIFY((inside = findList(sub)) != nullptr);
        QTRY_COMPARE(qobject_cast<FolderModel *>(inside->property("model").value<QObject *>())->rowCount(), 4);
        QQuickItem *here = findList(home.path());
        QVERIFY(here);
        QVERIFY(here->hasActiveFocus());
        const QPoint emptyStart = inside->mapToScene(QPointF(inside->width() / 2, rowH * 4.5)).toPoint();
        const QPoint emptyEnd = inside->mapToScene(QPointF(inside->width() / 2, rowH * 5.5)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, {}, emptyStart);
        QTest::mouseMove(window, emptyEnd);
        QTest::mouseRelease(window, Qt::LeftButton, {}, emptyEnd);
        QCoreApplication::processEvents();
        QCOMPARE(backend->path(), home.path());
        QVERIFY(here->hasActiveFocus());

        // Plain-clicking empty space in `inside` still enters `sub` with an empty selection.
        const QPoint emptyPt = inside->mapToScene(QPointF(inside->width() / 2, rowH * 4.5)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, emptyPt);
        QTRY_COMPARE(backend->path(), sub);
        QTRY_VERIFY(backend->folder()->selectedPaths().isEmpty());
    }

    // Navigating with the keyboard suppresses mouse hover highlights, and
    // navigating with the mouse suppresses keyboard-only focus highlights.
    void keyboardNavigationHidesMouseHoverAndMouseHidesKeyboardHighlights()
    {
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("Documents"));
        QVERIFY(QDir(home.path()).mkpath("Downloads"));
        QVERIFY(QDir(home.path()).mkpath("Work/alpha"));
        QVERIFY(QDir(home.path()).mkpath("Work/beta"));
        QVERIFY(QDir(home.path()).mkpath("Work/gamma"));
        const QString work = home.filePath("Work");

        FolioWindowFixture f(home.path(), work, QStringLiteral("columns"), QSize(1100, 640), 3);
        QVERIFY(f.ready);

        auto rowNamed = [&](QQuickItem *root, const QString &name) -> QQuickItem * {
            return findVisibleItem(root, [&](QQuickItem *it) {
                return it->property("name").toString() == name
                       && it->metaObject()->indexOfProperty("pointerHovered") >= 0;
            });
        };
        auto rowHighlight = [](QQuickItem *row) -> QQuickItem * {
            return row ? row->findChild<QQuickItem *>("rowHighlight") : nullptr;
        };

        QQuickItem *alpha = nullptr;
        QQuickItem *beta = nullptr;
        QQuickItem *gamma = nullptr;
        QTRY_VERIFY((alpha = rowNamed(f.pane, "alpha")) != nullptr
                    && (beta = rowNamed(f.pane, "beta")) != nullptr
                    && (gamma = rowNamed(f.pane, "gamma")) != nullptr);

        // 1. Moving the mouse onto an unselected row shows its hover highlight.
        const QPoint betaPt = beta->mapToScene(QPointF(beta->width() / 2, beta->height() / 2)).toPoint();
        QTest::mouseMove(f.window, betaPt);
        QTRY_VERIFY(beta->property("pointerHovered").toBool());
        QVERIFY(rowHighlight(beta)->property("color").value<QColor>().alpha() > 0);

        // 2. Bare modifier keys do not leave mouse mode (Ctrl/Shift+click stay pointer-driven).
        QTest::keyPress(f.window, Qt::Key_Control);
        QTest::keyRelease(f.window, Qt::Key_Control);
        QCoreApplication::processEvents();
        QVERIFY(beta->property("pointerHovered").toBool());

        // 3. Pressing a navigation key clears the mouse hover highlight even while
        //    the pointer sits still over that row (including a zero-delta move).
        QTest::keyClick(f.window, Qt::Key_Down); // selects beta
        QTRY_VERIFY(beta->property("current").toBool());
        QTest::keyClick(f.window, Qt::Key_Down); // selects gamma; pointer still on beta
        QTRY_VERIFY(gamma->property("current").toBool());
        QVERIFY(!beta->property("pointerHovered").toBool());
        QCOMPARE(rowHighlight(beta)->property("color").value<QColor>().alpha(), 0);
        QTest::mouseMove(f.window, betaPt); // stationary pointer stays in keyboard mode
        QCoreApplication::processEvents();
        QVERIFY(!beta->property("pointerHovered").toBool());

        // 4. Keyboard cursor ring (Ctrl+Up onto unselected beta) shows during
        //    keyboard navigation, then disappears as soon as the mouse moves.
        QTest::keyClick(f.window, Qt::Key_Up, Qt::ControlModifier);
        QTRY_VERIFY(beta->property("cursor").toBool());
        QVERIFY(beta->property("showCursor").toBool());
        const QPoint alphaPt = alpha->mapToScene(QPointF(alpha->width() / 2, alpha->height() / 2)).toPoint();
        QTest::mouseMove(f.window, alphaPt);
        QTRY_VERIFY(alpha->property("pointerHovered").toBool());
        QVERIFY(!beta->property("showCursor").toBool());

        // 5. Sidebar: Tab shortcut enters keyboard mode and shows keyed highlight;
        //    moving the mouse onto another sidebar row clears keyed and shows hover.
        auto sidebarRowNamed = [&](const QString &text) -> QQuickItem * {
            return findVisibleItem(f.sidebar, [&](QQuickItem *it) {
                return it->property("text").toString() == text
                       && it->metaObject()->indexOfProperty("keyed") >= 0;
            });
        };
        QQuickItem *docsRow = sidebarRowNamed("Documents");
        QQuickItem *dlRow = sidebarRowNamed("Downloads");
        QQuickItem *workRow = sidebarRowNamed("Work");
        QVERIFY(docsRow && dlRow && workRow);

        QTest::keyClick(f.window, Qt::Key_Tab);
        QTRY_VERIFY(f.sidebar->hasActiveFocus());
        QTRY_VERIFY(workRow->property("keyed").toBool());
        QVERIFY(!alpha->property("pointerHovered").toBool());

        const QPoint docsPt = docsRow->mapToScene(QPointF(docsRow->width() / 2, docsRow->height() / 2)).toPoint();
        QTest::mouseMove(f.window, docsPt);
        QTRY_VERIFY(docsRow->property("pointerHovered").toBool());
        QVERIFY(!workRow->property("keyed").toBool());

        QTest::keyClick(f.window, Qt::Key_Up);
        QTRY_VERIFY(dlRow->property("keyed").toBool());
        QVERIFY(!docsRow->property("pointerHovered").toBool());

        // Stationary click over a hidden dismiss button while in keyboard mode
        // opens the pinned folder instead of unpinning it.
        const QString pinDir = home.filePath("Work/gamma");
        f.places.pin(pinDir);
        QQuickItem *pinRow = nullptr;
        QTRY_VERIFY((pinRow = sidebarRowNamed("gamma")) != nullptr);
        QQuickItem *dismissBtn = findChildProp(pinRow, "glyph", QStringLiteral("close"));
        QVERIFY(dismissBtn);
        const QPoint dismissPt = dismissBtn->mapToScene(QPointF(dismissBtn->width() / 2, dismissBtn->height() / 2)).toPoint();
        QTest::mouseMove(f.window, dismissPt);
        QTRY_VERIFY(dismissBtn->isVisible());
        QTest::keyClick(f.window, Qt::Key_Up);
        QTRY_VERIFY(!dismissBtn->isVisible());
        QTest::mouseClick(f.window, Qt::LeftButton, {}, dismissPt);
        QTRY_COMPARE(f.backend->path(), pinDir);
        QVERIFY(f.places.isPinned(pinDir));
        f.backend->navigate(work);
        QTRY_COMPARE(f.backend->path(), work);

        // 6. Grid view: FileTile hover hides on keyboard navigation and cursor frame hides on mouse move.
        f.window->setProperty("viewMode", QStringLiteral("grid"));
        QMetaObject::invokeMethod(f.pane, "focusView");
        QQuickItem *tileAlpha = nullptr;
        QQuickItem *tileBeta = nullptr;
        QTRY_VERIFY((tileAlpha = rowNamed(f.pane, "alpha")) != nullptr
                    && (tileBeta = rowNamed(f.pane, "beta")) != nullptr);
        const QPoint tileBetaPt = tileBeta->mapToScene(QPointF(tileBeta->width() / 2, tileBeta->height() / 2)).toPoint();
        QTest::mouseMove(f.window, tileBetaPt);
        QTRY_VERIFY(tileBeta->property("pointerHovered").toBool());
        QTest::keyClick(f.window, Qt::Key_Right, Qt::ControlModifier);
        QTRY_VERIFY(!tileBeta->property("pointerHovered").toBool());

        // 7. IconButton (e.g. path bar Back button) clears its hover highlight on keyboard navigation.
        QQuickItem *backBtn = f.pane->findChild<QQuickItem *>("backButton");
        QVERIFY(backBtn);
        const QPoint backPt = backBtn->mapToScene(QPointF(backBtn->width() / 2, backBtn->height() / 2)).toPoint();
        QTest::mouseMove(f.window, backPt);
        QTRY_VERIFY(backBtn->property("pointerHovered").toBool());
        QTest::keyClick(f.window, Qt::Key_Down);
        QTRY_VERIFY(!backBtn->property("pointerHovered").toBool());
    }

    void internalDragAllowsWheelScrollAndDrops()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto createFile = [](const QString &path, const QByteArray &bytes) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly))
                f.write(bytes);
        };
        const QString sourceFile = tmp.filePath("note.txt");
        createFile(sourceFile, "hello");
        QStringList folders;
        for (int i = 0; i < 30; ++i) {
            const QString dir = tmp.filePath(QStringLiteral("folder_%1").arg(i, 2, 10, QLatin1Char('0')));
            QVERIFY(QDir().mkpath(dir));
            folders.append(dir);
        }

        Theme theme;
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("testFolders", folders);

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                id: win
                width: 300
                height: 200
                visible: true
                property alias dragObj: dragObj
                property alias listView: listView
                property int promotedCount: 0
                InternalDrag {
                    id: dragObj
                    objectName: "dragObj"
                    onPromoteToExternal: win.promotedCount += 1
                }
                ListView {
                    id: listView
                    objectName: "listView"
                    anchors.fill: parent
                    acceptedButtons: Qt.NoButton
                    model: testFolders
                    KineticScroll { target: listView }
                    delegate: Item {
                        required property string modelData
                        width: listView.width
                        height: 40
                        ItemDrop {
                            folder: parent.modelData
                            springs: false
                        }
                    }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/InternalDragScrollTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *dragObj = root->findChild<InternalDrag *>("dragObj");
        auto *listView = root->findChild<QQuickItem *>("listView");
        QVERIFY(dragObj && listView);

        const QPointF cursorPos(100, 100);
        dragObj->start(window, fileOps.uriList({sourceFile}), cursorPos);
        QVERIFY(dragObj->active());

        // Scroll down with a discrete wheel event while dragging.
        QWheelEvent wheel(cursorPos, window->mapToGlobal(cursorPos), QPoint(), QPoint(0, -360),
                          Qt::LeftButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &wheel);
        QTRY_VERIFY(listView->property("contentY").toReal() > 150.0);

        // Wait briefly for the scroll animation to settle, then release to drop.
        QTest::qWait(160);
        const qreal scrolledY = listView->property("contentY").toReal();
        const int expectedIdx = qBound(0, int((scrolledY + cursorPos.y()) / 40.0), folders.size() - 1);

        QMouseEvent release(QEvent::MouseButtonRelease, cursorPos, window->mapToGlobal(cursorPos),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &release);
        QVERIFY(!dragObj->active());
        QTRY_VERIFY(QFileInfo::exists(folders.at(expectedIdx) + "/note.txt"));
        QVERIFY(!QFileInfo::exists(sourceFile));

        // Dragging outside the window bounds promotes to an external drag.
        const QString secondFile = tmp.filePath("other.txt");
        createFile(secondFile, "world");
        dragObj->start(window, fileOps.uriList({secondFile}), cursorPos);
        QVERIFY(dragObj->active());
        const QPointF outside(-20, 100);
        QMouseEvent moveOut(QEvent::MouseMove, outside, window->mapToGlobal(outside),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(window, &moveOut);
        QVERIFY(!dragObj->active());
        QCOMPARE(window->property("promotedCount").toInt(), 1);
    }

    void mainWindowDragFromFileRowAllowsWheelScrollAndDrops()
    {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString work = home.filePath("Work");
        QVERIFY(QDir().mkpath(work));
        const QString notePath = work + "/00_note.txt";
        const QString fileA = work + "/01_a.txt";
        const QString fileB = work + "/02_b.txt";
        for (const QString &p : {notePath, fileA, fileB}) {
            QFile out(p);
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write("hello");
        }
        for (int i = 0; i < 30; ++i)
            QVERIFY(QDir().mkpath(work + QStringLiteral("/folder_%1").arg(i, 2, 10, QLatin1Char('0'))));

        FolioWindowFixture f(home.path(), work, QStringLiteral("list"), QSize(900, 500), 33);
        QVERIFY(f.ready);

        auto rowNamed = [&](const QString &name) -> QQuickItem * {
            return findVisibleItem(f.pane, [&](QQuickItem *it) {
                return it->property("name").toString() == name
                       && it->metaObject()->indexOfProperty("pointerHovered") >= 0;
            });
        };

        QQuickItem *noteRow = nullptr;
        QTRY_VERIFY((noteRow = rowNamed("00_note.txt")) != nullptr);
        auto *list = findVisibleItem(f.pane, [](QQuickItem *it) {
            return it->inherits("QQuickListView");
        });
        QVERIFY(list);

        auto *internalDrag = f.window->findChild<InternalDrag *>("internalDrag");
        auto *ghost = f.window->findChild<QQuickItem *>("internalDragGhost");
        QVERIFY(internalDrag && ghost);

        const QPoint startPt = noteRow->mapToScene(QPointF(80, noteRow->height() / 2)).toPoint();
        QTest::mouseMove(f.window, startPt);
        QTest::mousePress(f.window, Qt::LeftButton, Qt::NoModifier, startPt);
        const QPoint dragPt(startPt.x(), startPt.y() + 40);
        QMouseEvent move1(QEvent::MouseMove, QPointF(dragPt), f.window->mapToGlobal(QPointF(dragPt)),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(f.window, &move1);
        QTRY_VERIFY(internalDrag->active());
        QVERIFY(ghost->parentItem() != nullptr);

        // Scroll down with mouse wheel while left button is still held.
        QWheelEvent wheel(QPointF(dragPt), f.window->mapToGlobal(QPointF(dragPt)),
                          QPoint(), QPoint(0, -480),
                          Qt::LeftButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(f.window, &wheel);
        QTRY_VERIFY(list->property("contentY").toReal() > 150.0);
        QTest::qWait(180);

        // Release over whatever folder scrolled under dragPt.
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(dragPt), f.window->mapToGlobal(QPointF(dragPt)),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QGuiApplication::sendEvent(f.window, &release);
        QTRY_VERIFY(!internalDrag->active());
        QTRY_VERIFY(!QFileInfo::exists(notePath));

        // Escape cancels an active drag even when multiple files are selected
        // (FolderPane's Escape shortcut must not swallow it), so releasing does not move files.
        list->setProperty("contentY", 0.0);
        QTest::qWait(50);
        QQuickItem *rowA = nullptr;
        QQuickItem *rowB = nullptr;
        QTRY_VERIFY((rowA = rowNamed("01_a.txt")) != nullptr
                    && (rowB = rowNamed("02_b.txt")) != nullptr);

        const QPoint ptA = rowA->mapToScene(QPointF(80, rowA->height() / 2)).toPoint();
        const QPoint ptB = rowB->mapToScene(QPointF(80, rowB->height() / 2)).toPoint();
        QTest::mouseClick(f.window, Qt::LeftButton, Qt::NoModifier, ptA);
        QTest::mouseClick(f.window, Qt::LeftButton, Qt::ControlModifier, ptB);
        QTRY_COMPARE(f.backend->folder()->selectedCount(), 2);

        QTest::mousePress(f.window, Qt::LeftButton, Qt::NoModifier, ptA);
        const QPoint overFolder(ptA.x(), ptA.y() + 80);
        QMouseEvent move2(QEvent::MouseMove, QPointF(overFolder), f.window->mapToGlobal(QPointF(overFolder)),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QGuiApplication::sendEvent(f.window, &move2);
        QTRY_VERIFY(internalDrag->active());
        QVERIFY(QGuiApplication::overrideCursor() != nullptr);
        QCOMPARE(QGuiApplication::overrideCursor()->shape(), Qt::DragMoveCursor);

        QTest::keyClick(f.window, Qt::Key_Escape);
        QTRY_VERIFY(!internalDrag->active());
        QVERIFY(QGuiApplication::overrideCursor() == nullptr);
        QCOMPARE(f.backend->folder()->selectedCount(), 2);

        QMouseEvent releaseAfterCancel(QEvent::MouseButtonRelease, QPointF(overFolder),
                                       f.window->mapToGlobal(QPointF(overFolder)),
                                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QGuiApplication::sendEvent(f.window, &releaseAfterCancel);
        QTest::qWait(80);
        QVERIFY(QFileInfo::exists(fileA));
        QVERIFY(QFileInfo::exists(fileB));
    }

    void internalDragTracksLongCoastAndDropActionCursor()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString sourceFile = tmp.filePath("coast.txt");
        {
            QFile out(sourceFile);
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write("coast");
        }
        QStringList folders;
        for (int i = 0; i < 60; ++i) {
            const QString dir = tmp.filePath(QStringLiteral("dir_%1").arg(i, 2, 10, QLatin1Char('0')));
            QVERIFY(QDir().mkpath(dir));
            folders.append(dir);
        }

        Theme theme;
        FileOps fileOps;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fileOps", &fileOps);
        engine.rootContext()->setContextProperty("testFolders", folders);

        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Folio 1.0
            Window {
                id: win
                width: 300
                height: 200
                visible: true
                InternalDrag { id: dragObj; objectName: "dragObj" }
                ListView {
                    id: listView
                    objectName: "listView"
                    anchors.fill: parent
                    acceptedButtons: Qt.NoButton
                    flickDeceleration: 600
                    maximumFlickVelocity: 5000
                    model: testFolders
                    delegate: Item {
                        required property string modelData
                        width: listView.width
                        height: 40
                        ItemDrop {
                            folder: parent.modelData
                            springs: false
                        }
                    }
                }
            }
        )", QUrl::fromLocalFile(sourceFolder() + "/InternalDragCoastTest.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY(root);
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *dragObj = root->findChild<InternalDrag *>("dragObj");
        auto *listView = root->findChild<QQuickItem *>("listView");
        QVERIFY(dragObj && listView);

        const QPointF cursorPos(100, 100);
        dragObj->start(window, fileOps.uriList({sourceFile}), cursorPos);
        QVERIFY(dragObj->active());
        QTRY_VERIFY(!fileOps.dropHint().isEmpty());
        const QString initialHint = fileOps.dropHint();

        // Trigger wheel tracking, then kick off a flick coast lasting > 400 ms.
        QWheelEvent wheel(cursorPos, window->mapToGlobal(cursorPos), QPoint(), QPoint(0, -120),
                          Qt::LeftButton, Qt::NoModifier, Qt::ScrollEnd, false);
        QGuiApplication::sendEvent(window, &wheel);
        QMetaObject::invokeMethod(listView, "flick", Q_ARG(qreal, 0.0), Q_ARG(qreal, -1400.0));

        QTest::qWait(450);
        const QString midCoastHint = fileOps.dropHint();
        QVERIFY(midCoastHint != initialHint);

        QTest::qWait(500);
        const QString laterHint = fileOps.dropHint();
        QVERIFY(laterHint != midCoastHint);

        dragObj->cancel();
        QVERIFY(!dragObj->active());
    }
};

QTEST_MAIN(UiTests)
#include "test_ui.moc"
