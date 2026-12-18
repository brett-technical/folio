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

namespace {

constexpr int kScrollReplayIntervalMs = 30;
constexpr int kScrollReplayMaxTicks = 10;

void sendDragEnter(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
                   const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods,
                   bool *accepted) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    QDragEnterEvent ev(pos, actions, data, buttons, mods);
#else
    QDragEnterEvent ev(pos.toPoint(), actions, data, buttons, mods);
#endif
    QCoreApplication::sendEvent(window, &ev);
    if (accepted)
        *accepted = ev.isAccepted();
}

void sendDragMove(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
                  const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods,
                  bool *accepted) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    QDragMoveEvent ev(pos, actions, data, buttons, mods);
#else
    QDragMoveEvent ev(pos.toPoint(), actions, data, buttons, mods);
#endif
    QCoreApplication::sendEvent(window, &ev);
    if (accepted)
        *accepted = ev.isAccepted();
}

void sendDrop(QQuickWindow *window, const QPointF &pos, Qt::DropActions actions,
              const QMimeData *data, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
    QDropEvent ev(pos, actions, data, buttons, mods);
    QCoreApplication::sendEvent(window, &ev);
}

} // namespace

InternalDrag::InternalDrag(QObject *parent) : QObject(parent) {
    m_scrollReplayTimer.setInterval(kScrollReplayIntervalMs);
    connect(&m_scrollReplayTimer, &QTimer::timeout, this, [this]() {
        if (!m_active || --m_scrollReplayTicks < 0) {
            m_scrollReplayTimer.stop();
            return;
        }
        replayMove();
    });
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

    m_window->installEventFilter(this);
    emit activeChanged();
    emit positionChanged();

    bool accepted = false;
    m_synthesizing = true;
    sendDragEnter(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers, &accepted);
    m_synthesizing = false;
    updateCursor(accepted, m_modifiers);
}

void InternalDrag::cancel() {
    finish(true);
}

void InternalDrag::replayMove() {
    if (!m_active || !m_window || !m_mimeData || m_synthesizing)
        return;
    m_modifiers = QGuiApplication::keyboardModifiers();
    bool accepted = false;
    m_synthesizing = true;
    sendDragMove(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers, &accepted);
    m_synthesizing = false;
    if (m_active)
        updateCursor(accepted, m_modifiers);
}

void InternalDrag::updateCursor(bool accepted, Qt::KeyboardModifiers modifiers) {
    const Qt::CursorShape shape = !accepted
        ? Qt::ForbiddenCursor
        : (modifiers & Qt::ControlModifier) ? Qt::DragCopyCursor : Qt::DragMoveCursor;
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
    m_scrollReplayTicks = 0;
    const bool wasActive = m_active;
    QPointer<QQuickWindow> win = m_window;

    m_active = false;
    if (win)
        win->removeEventFilter(this);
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
    if (!m_active || m_synthesizing || watched != m_window)
        return false;

    switch (event->type()) {
    case QEvent::MouseMove: {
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

        bool accepted = false;
        m_synthesizing = true;
        sendDragMove(m_window, m_position, m_actions, m_mimeData.get(), m_buttons, m_modifiers, &accepted);
        m_synthesizing = false;
        if (m_active)
            updateCursor(accepted, m_modifiers);
        return true;
    }

    case QEvent::Wheel: {
        // Let the wheel event scroll the ListView/GridView/Sidebar underneath,
        // then replay the drag position as the view scrolls so DropAreas track
        // whichever folder moves under the held cursor.
        m_scrollReplayTicks = kScrollReplayMaxTicks;
        if (!m_scrollReplayTimer.isActive())
            m_scrollReplayTimer.start();
        QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
        return false;
    }

    case QEvent::MouseButtonRelease: {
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
            sendDragMove(win, pos, actions, mime.get(), buttons, mods, nullptr);
            sendDrop(win, pos, actions, mime.get(), buttons, mods);
            m_synthesizing = false;
        }
        return false;
    }

    case QEvent::KeyPress: {
        const auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            cancel();
            return true;
        }
        if (ke->key() == Qt::Key_Control || ke->key() == Qt::Key_Shift)
            QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
        return false;
    }

    case QEvent::KeyRelease: {
        const auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Control || ke->key() == Qt::Key_Shift)
            QMetaObject::invokeMethod(this, &InternalDrag::replayMove, Qt::QueuedConnection);
        return false;
    }

    case QEvent::WindowDeactivate:
        cancel();
        return false;

    default:
        return false;
    }
}
