#pragma once

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>
#include <QVector>
#include <memory>

class QMimeData;

// In-window file drag session that keeps Wayland pointer ownership inside the
// Folio window so scroll wheel and touchpad scrolling continue working while
// holding a file. Synthesizes standard QDragEnter/Move/Leave/Drop events for
// DropArea targets, and promotes to a native OS drag if the pointer leaves
// the window.
class InternalDrag : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QPointF position READ position NOTIFY positionChanged)

public:
    explicit InternalDrag(QObject *parent = nullptr);
    ~InternalDrag() override;

    bool active() const { return m_active; }
    QPointF position() const { return m_position; }

    Q_INVOKABLE void start(QQuickWindow *window, const QString &uriList, const QPointF &startPos);
    Q_INVOKABLE void cancel();

signals:
    void activeChanged();
    void positionChanged();
    void promoteToExternal();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct WatchedFlickable {
        QPointer<QQuickItem> item;
        qreal lastX = 0.0;
        qreal lastY = 0.0;
    };

    bool belongsToWindow(QObject *obj) const;
    void trackFlickablesUnderCursor();
    void pollScrollReplay();
    void replayMove();
    void updateCursor(bool accepted, Qt::DropAction action);
    void clearCursor();
    void finish(bool sendLeave);

    QPointer<QQuickWindow> m_window;
    std::unique_ptr<QMimeData> m_mimeData;
    QPointF m_position;
    Qt::DropActions m_actions = Qt::MoveAction | Qt::CopyAction | Qt::LinkAction;
    Qt::MouseButtons m_buttons = Qt::LeftButton;
    Qt::KeyboardModifiers m_modifiers = Qt::NoModifier;
    bool m_active = false;
    bool m_synthesizing = false;
    bool m_cursorOverridden = false;
    QTimer m_scrollReplayTimer;
    QVector<WatchedFlickable> m_watchedFlickables;
    int m_scrollIdleTicks = 0;
};
