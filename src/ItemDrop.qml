import QtQuick

// Files dropped on a folder (a row, a tile or a sidebar place) land inside it,
// or in the trash when `trashes` is set: moved within a drive and copied to
// another, or as Ctrl (copy) and Shift (move) say. Holding files over a folder springs it
// open after a second, blinking its highlight on the way.
DropArea {
    id: area

    // The folder files drop into (empty disables folder drops).
    property string folder: ""
    // Trash takes dropped files instead of moving them into a folder, and never
    // springs open.
    property bool trashes: false
    // Whether holding files over it springs it open. A folder in the path
    // bar doesn't: it's somewhere to drop, not somewhere to look into.
    property bool springs: true
    // Which pane's file work handles the drop (the sidebar follows the active pane).
    property var ops: fileOps

    // Highlight for the drag, off during SpringOpen's blinks.
    readonly property bool lit: containsDrag && spring.lit
    signal opened()

    anchors.fill: parent
    enabled: folder.length > 0 || trashes
    keys: ["text/uri-list"]

    // The folder and file work the hint was last given to: taken back when
    // the drag leaves, and when this goes or its target changes under it (a
    // folder springing open replaces the view, or split focus switches panes).
    property string hovering: ""
    property var hoveringOps: null
    property var hoveringUrls: []
    function unhover() {
        if (hovering.length === 0)
            return
        if (hoveringOps)
            hoveringOps.leaveDrop(hovering)
        hovering = ""
        hoveringOps = null
        hoveringUrls = []
    }
    // What a drop here would do is said in the window while it's held
    // here: copy or move, as Ctrl and Shift choose.
    function acceptDrag(drag) {
        if (trashes) {
            if (drag.hasUrls)
                drag.accept(Qt.MoveAction)
            else
                drag.accepted = false
            return drag.accepted
        }
        const action = ops.plannedDropAction(drag.urls, folder)
        if (action === Qt.IgnoreAction) {
            drag.accepted = false
            return false
        }
        drag.accept(action)
        return true
    }
    onEntered: (drag) => {
        if (acceptDrag(drag) && !trashes) {
            if (hovering.length > 0 && (hovering !== folder || hoveringOps !== ops))
                unhover()
            hovering = folder
            hoveringOps = ops
            hoveringUrls = drag.urls
            ops.hoverDrop(drag.urls, folder)
        } else {
            unhover()
        }
    }
    onPositionChanged: (drag) => {
        if (!acceptDrag(drag))
            unhover()
    }
    onExited: unhover()
    onFolderChanged: unhover()
    onOpsChanged: {
        if (hovering.length === 0)
            return
        const urls = hoveringUrls
        const target = hovering
        unhover()
        if (containsDrag && !trashes && ops && target === folder && ops.canDrop(urls, folder)) {
            hovering = folder
            hoveringOps = ops
            hoveringUrls = urls
            ops.hoverDrop(urls, folder)
        }
    }
    onEnabledChanged: unhover()
    Component.onDestruction: unhover()
    onDropped: (drop) => {
        unhover()
        let action = Qt.IgnoreAction
        if (trashes) {
            if (!drop.hasUrls)
                return
            ops.trash(ops.localPaths(drop.urls))
            action = Qt.MoveAction
        } else {
            if (!ops.canDrop(drop.urls, folder))
                return
            action = ops.dropInto(drop.urls, folder)
        }
        if (action === Qt.IgnoreAction) {
            drop.accepted = false
            return
        }
        const moved = action === Qt.MoveAction
        // The app the files came from hears what was done with them: one
        // that removes what was moved mustn't hear of a move when they
        // were copied (Ctrl held, or onto another drive).
        // One that offers only a move is told nothing was done to its files,
        // which is so: they were copied, and are still where they were.
        drop.accept(moved && (drop.supportedActions & Qt.MoveAction) ? Qt.MoveAction
                    : drop.supportedActions & Qt.CopyAction ? Qt.CopyAction
                    : moved ? drop.proposedAction : Qt.IgnoreAction)
    }

    SpringOpen {
        id: spring
        held: area.containsDrag && !area.trashes && area.springs
        onOpened: area.opened()
    }
}
