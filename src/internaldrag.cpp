#include "internaldrag.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QRectF>
#include <QUrl>
#include <QWheelEvent>
#include <QtMath>

namespace {

constexpr int kScrollReplayIntervalMs = 30;
// Wait a few ticks after motion stops so KineticScroll's initial ease-out has
// started and settled before stopping the replay timer.
constexpr int kScrollSettleTicks = 6;

struct DragResult {
    bool accepted = false;
    Qt::DropAction action = Qt::IgnoreAction;
};

DragResult sendDragEnter(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
                         const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    QDragEnterEvent ev(pos, actions, data, buttons, mods);
#else
    QDragEnterEvent ev(pos.toPoint(), actions, data, buttons, mods);
#endif
    QCoreApplication::sendEvent(window, &ev);
    return {ev.isAccepted(), ev.dropAction()};
}

DragResult sendDragMove(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
                        const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    QDragMoveEvent ev(pos, actions, data, buttons, mods);
#else
    QDragMoveEvent ev(pos.toPoint(), actions, data, buttons, mods);
#endif
    QCoreApplication::sendEvent(window, &ev);
    return {ev.isAccepted(), ev.dropAction()};
}

void sendDrop(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
              const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
    QDropEvent ev(pos, actions, data, buttons, mods);
    QCoreApplication::sendEvent(window, &ev);
}

} // namespace

InternalDrag::InternalDrag(QObject *parent) : QObject(parent) {
    m_scrollReplayTimer.setInterval(kScrollReplayIntervalMs);
    connect(&m_scrollReplayTimer, &QTimer::timeout, this, &InternalDrag::pollScrollReplay);
}

InternalDrag::~InternalDrag() {
    finish(true);
}

void InternalDrag::start(QQuickWindow *window, const QString &uriList, const QPointF &startPos) {
    finish(true);
    if (!window || uriList.isEmpty())
        return;

    QList<QUrl> urls;
    for (const QString &line : uriList.split(u'\n', Qt::SkipEmptyParts)) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty())
            urls.append(QUrl::fromEncoded(trimmed.toUtf8()));
    }
    if (urls.isEmpty())
        return;

    m_mimeData = std::make_unique<QMimeData>();
    m_mimeData->setUrls(urls);
    m_window = window;
    m_position = startPos;
    m_buttons = Qt::LeftButton;
    m_modifiers = QGuiApplication::keyboardModifiers();
    m_active = true;

    if (auto *app = QCoreApplication::instance())
        app->installEventFilter(this);
    emit activeChanged();
    emit positionChanged();

    m_synthesizing = true;
    sendDragEnter(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers);
    const DragResult res = sendDragMove(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers);
    m_synthesizing = false;
    if (m_active)
        updateCursor(res.accepted, res.action);
}

void InternalDrag::cancel() {
    finish(true);
}

bool InternalDrag::belongsToWindow(QObject *obj) const {
    if (!m_window || !obj)
        return false;
    if (obj == m_window)
        return true;
    if (const auto *item = qobject_cast<const QQuickItem *>(obj))
        return item->window() == m_window;
    return false;
}

void InternalDrag::trackFlickablesUnderCursor() {
    m_watchedFlickables.clear();
    if (!m_window || !m_window->contentItem())
        return;

    QVector<QQuickItem *> stack{m_window->contentItem()};
    while (!stack.isEmpty()) {
        QQuickItem *item = stack.takeLast();
        if (!item || !item->isVisible())
            continue;
        if (item->inherits("QQuickFlickable")) {
            const QPointF local = item->mapFromScene(m_position);
            if (item->boundingRect().contains(local)) {
                m_watchedFlickables.push_back({
                    item,
                    item->property("contentX").toReal(),
                    item->property("contentY").toReal(),
                });
            }
        }
        for (QQuickItem *child : item->childItems())
            stack.push_back(child);
    }
}

void InternalDrag::pollScrollReplay() {
    if (!m_active || !m_window) {
        m_scrollReplayTimer.stop();
        return;
    }

    bool stillMoving = false;
    for (WatchedFlickable &wf : m_watchedFlickables) {
        if (!wf.item)
            continue;
        const qreal x = wf.item->property("contentX").toReal();
        const qreal y = wf.item->property("contentY").toReal();
        const bool moved = qAbs(x - wf.lastX) > 0.25 || qAbs(y - wf.lastY) > 0.25;
        wf.lastX = x;
        wf.lastY = y;
        if (moved || wf.item->property("moving").toBool() || wf.item->property("flicking").toBool())
            stillMoving = true;
    }

    replayMove();

    if (stillMoving) {
        m_scrollIdleTicks = 0;
    } else if (++m_scrollIdleTicks >= kScrollSettleTicks) {
        m_scrollReplayTimer.stop();
        m_watchedFlickables.clear();
    }
}

void InternalDrag::replayMove() {
    if (!m_active || !m_window || !m_mimeData || m_synthesizing)
        return;
    m_modifiers = QGuiApplication::keyboardModifiers();
    m_synthesizing = true;
    const DragResult res = sendDragMove(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers);
    m_synthesizing = false;
    if (m_active)
        updateCursor(res.accepted, res.action);
}

void InternalDrag::updateCursor(bool accepted, Qt::DropAction action) {
    Qt::CursorShape shape = Qt::ForbiddenCursor;
    if (accepted) {
        if (action == Qt::LinkAction)
            shape = Qt::DragLinkCursor;
        else if (action == Qt::CopyAction)
            shape = Qt::DragCopyCursor;
        else
            shape = Qt::DragMoveCursor;
    }
    if (m_cursorOverridden) {
        QGuiApplication::changeOverrideCursor(QCursor(shape));
    } else {
        QGuiApplication::setOverrideCursor(QCursor(shape));
        m_cursorOverridden = true;
    }
}

void InternalDrag::clearCursor() {
    if (m_cursorOverridden) {
        QGuiApplication::restoreOverrideCursor();
        m_cursorOverridden = false;
    }
}

void InternalDrag::finish(bool sendLeave) {
    m_scrollReplayTimer.stop();
    m_scrollIdleTicks = 0;
    m_watchedFlickables.clear();
    const bool wasActive = m_active;
    QPointer<QQuickWindow> win = m_window;

    m_active = false;
    if (auto *app = QCoreApplication::instance())
        app->removeEventFilter(this);
    m_window = nullptr;
    clearCursor();

    if (wasActive && sendLeave && win) {
        m_synthesizing = true;
        QDragLeaveEvent leave;
        QCoreApplication::sendEvent(win, &leave);
        m_synthesizing = false;
    }

    m_mimeData.reset();
    if (wasActive)
        emit activeChanged();
}

bool InternalDrag::eventFilter(QObject *watched, QEvent *event) {
    if (!m_active || m_synthesizing || !m_window)
        return false;

    switch (event->type()) {
    case QEvent::ShortcutOverride: {
        // Claim ShortcutOverride while dragging so Escape cancels the drag
        // instead of activating FolderPane's Escape shortcut, and ordinary
        // file shortcuts cannot fire mid-drag.
        if (belongsToWindow(watched)) {
            event->accept();
            return true;
        }
        return false;
    }

    case QEvent::KeyPress: {
        if (!belongsToWindow(watched))
            return false;
        const auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            cancel();
            return true;
        }
        if (ke->key() == Qt::Key_Control || ke->key() == Qt::Key_Shift) {
            QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
            return false;
        }
        return true;
    }

    case QEvent::KeyRelease: {
        if (!belongsToWindow(watched))
            return false;
        const auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Control || ke->key() == Qt::Key_Shift)
            QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
        return false;
    }

    case QEvent::MouseMove: {
        if (watched != m_window)
            return false;
        const auto *me = static_cast<QMouseEvent *>(event);
        m_position = me->position();
        m_buttons = me->buttons();
        m_modifiers = me->modifiers();
        emit positionChanged();

        if ((m_buttons & Qt::LeftButton) == 0) {
            finish(true);
            return false;
        }

        const QRectF bounds(0, 0, m_window->width(), m_window->height());
        if (!bounds.contains(m_position)) {
            finish(true);
            emit promoteToExternal();
            return false;
        }

        m_synthesizing = true;
        const DragResult res = sendDragMove(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers);
        m_synthesizing = false;
        if (m_active)
            updateCursor(res.accepted, res.action);
        return true;
    }

    case QEvent::Wheel: {
        if (watched != m_window)
            return false;
        // Let the wheel event scroll the ListView/GridView/Sidebar underneath,
        // and keep replaying the drag position while any flickable under the
        // pointer continues easing or coasting.
        trackFlickablesUnderCursor();
        m_scrollIdleTicks = 0;
        if (!m_scrollReplayTimer.isActive())
            m_scrollReplayTimer.start();
        QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
        return false;
    }

    case QEvent::MouseButtonRelease: {
        if (watched != m_window)
            return false;
        const auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() != Qt::LeftButton)
            return false;
        m_position = me->position();
        m_buttons = me->buttons();
        m_modifiers = me->modifiers();

        QPointer<QQuickWindow> win = m_window;
        auto mime = std::move(m_mimeData);
        const QPointF pos = m_position;
        const Qt::DropActions actions = m_actions;
        const Qt::MouseButtons buttons = m_buttons;
        const Qt::KeyboardModifiers mods = m_modifiers;

        finish(false);
        if (win && mime) {
            m_synthesizing = true;
            sendDragMove(win, pos, actions, mime.get(), buttons, mods);
            sendDrop(win, pos, actions, mime.get(), buttons, mods);
            m_synthesizing = false;
        }
        return false;
    }

    case QEvent::WindowDeactivate:
        if (watched == m_window)
            cancel();
        return false;

    default:
        return false;
    }
}
