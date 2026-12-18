import QtQuick
import Folio 1.0

// The drag of files out of a view. It's the window's rather than the row's
// or tile's it began on, so it outlives them: a folder that springs open
// under the drag replaces the view the drag started in.
//
// Starts as an in-window drag (InternalDrag) so Wayland doesn't grab away
// scroll-wheel events while moving files within Folio; if the pointer leaves
// the window, it promotes seamlessly to Qt's native Drag.Automatic so drops
// into external applications still work.
Item {
    id: dragRoot

    property url ghostPicture: ""
    property point ghostHotSpot: Qt.point(0, 0)
    readonly property bool internalActive: internalDrag.active

    // The files as a URI list, the picture that follows the pointer, and
    // where on it the pointer holds.
    function start(uriList, picture, hotSpot, scenePos) {
        Drag.mimeData = { "text/uri-list": uriList }
        // Cleared first: Qt (6.12) reloads a new picture at the size of the
        // one before, which for a grab only warns ("Ignoring sourceSize").
        Drag.imageSource = ""
        Drag.imageSource = picture
        Drag.hotSpot = hotSpot
        ghostPicture = ""
        ghostPicture = picture
        ghostHotSpot = hotSpot
        if (dragRoot.Window.window && scenePos !== undefined)
            internalDrag.start(dragRoot.Window.window, uriList, scenePos)
        else
            starter.start()
    }

    // Dragging a selected item takes the whole selection along; pass the
    // pane's folder in split view so the right pane reads its own selection.
    function startItem(path, selected, picture, hotSpot, folder, scenePos) {
        const sourceFolder = folder || backend.folder
        start(fileOps.uriList(selected && sourceFolder && sourceFolder.selectedCount > 1
                              ? sourceFolder.selectedPaths() : [path]),
              picture, hotSpot, scenePos)
    }

    InternalDrag {
        id: internalDrag
        objectName: "internalDrag"
        onPromoteToExternal: starter.start()
    }

    // Floating drag preview during in-window drags.
    Image {
        id: ghost
        objectName: "internalDragGhost"
        parent: dragRoot.Window.contentItem
        z: 10000
        visible: internalDrag.active && ghost.source.toString().length > 0
        source: internalDrag.active ? dragRoot.ghostPicture : ""
        x: Math.round(internalDrag.position.x - dragRoot.ghostHotSpot.x)
        y: Math.round(internalDrag.position.y - dragRoot.ghostHotSpot.y)
        opacity: 0.85
    }

    // Dragged, a file is one for the sidebar, a folder or another app.
    // MoveAction is intentionally omitted so Qt Quick's automatic drag
    // doesn't default to moving files on drops into external applications.
    Drag.dragType: Drag.Automatic
    Drag.supportedActions: Qt.CopyAction | Qt.LinkAction

    // Qt runs the whole drag inside the change to active. That's done from
    // here, not from the handler of a row that may be gone before it ends.
    Timer {
        id: starter
        interval: 0
        onTriggered: dragRoot.Drag.active = true
    }
}
