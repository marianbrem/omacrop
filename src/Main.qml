import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1100
    height: 720
    minimumWidth: 640
    minimumHeight: 460
    visible: true
    title: backend.hasImage ? backend.fileName + " — Omacrop" : "Omacrop"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color quiet: Qt.alpha(theme.foreground, 0.7)
    readonly property bool editing: backend.hasImage && !help.opened

    // The numbers of the enumeration in backend.h, as are those of its shape.
    function problemText(problem, detail) {
        switch (problem) {
        case 1: return qsTr("Only local files can be opened.")
        case 2: return qsTr("Could not open the image: %1").arg(detail)
        case 3: return qsTr("Could not save the crop: %1").arg(detail)
        case 4: return detail
        case 5: return qsTr("Could not set the background: %1").arg(detail)
        }
        return ""
    }

    function pixels(width, height) {
        return width + " × " + height
    }

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: win.close() }
    Shortcut { sequences: ["O", StandardKey.Open]; enabled: !help.opened; onActivated: picker.openImage() }
    Shortcut { sequences: ["Space", "Return", "Enter", StandardKey.Save]; enabled: win.editing; onActivated: backend.save() }
    Shortcut { sequence: "B"; enabled: win.editing && backend.canSetBackground; onActivated: backend.setAsBackground() }
    Shortcut { sequence: "R"; enabled: win.editing; onActivated: backend.resetCrop() }
    Shortcut { sequences: ["+", "="]; enabled: win.editing; onActivated: backend.scaleCrop(1.05) }
    Shortcut { sequence: "-"; enabled: win.editing; onActivated: backend.scaleCrop(1 / 1.05) }
    Shortcut {
        sequence: "Tab"
        enabled: !help.opened && backend.displays.length > (backend.shape === 0 ? 1 : 0)
        // From a square or custom crop, back to the display it left.
        onActivated: backend.selectDisplay(backend.shape === 0 ? (backend.displayIndex + 1) % backend.displays.length
                                                               : backend.displayIndex)
    }
    Shortcut { sequence: "S"; enabled: !help.opened; onActivated: backend.selectShape(1) }
    Shortcut { sequence: "C"; enabled: !help.opened; onActivated: backend.selectShape(2) }
    Instantiator {
        model: 9
        delegate: Shortcut {
            required property int index
            sequence: String(index + 1)
            enabled: !help.opened
            onActivated: backend.selectDisplay(index)
        }
    }
    Shortcut { sequence: "Left"; enabled: win.editing; onActivated: backend.nudge(-10, 0) }
    Shortcut { sequence: "Right"; enabled: win.editing; onActivated: backend.nudge(10, 0) }
    Shortcut { sequence: "Up"; enabled: win.editing; onActivated: backend.nudge(0, -10) }
    Shortcut { sequence: "Down"; enabled: win.editing; onActivated: backend.nudge(0, 10) }
    Shortcut { sequence: "Shift+Left"; enabled: win.editing; onActivated: backend.nudge(-1, 0) }
    Shortcut { sequence: "Shift+Right"; enabled: win.editing; onActivated: backend.nudge(1, 0) }
    Shortcut { sequence: "Shift+Up"; enabled: win.editing; onActivated: backend.nudge(0, -1) }
    Shortcut { sequence: "Shift+Down"; enabled: win.editing; onActivated: backend.nudge(0, 1) }

    component AccentButton: Button {
        id: accentButton
        highlighted: true
        Material.roundedScale: theme.radius
        focusPolicy: Qt.NoFocus
        // A highlighted button colors its caption by Material's own rule,
        // which can't be read on every accent.
        contentItem: Label {
            text: accentButton.text
            font: accentButton.font
            color: theme.accentForeground
            opacity: accentButton.enabled ? 1 : 0.5
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    // One of the shapes to crop to, in the bar.
    component Chip: Rectangle {
        id: chip
        property string name
        property string ratio
        property string tip
        property bool current: false
        signal clicked

        Layout.preferredWidth: chipRow.implicitWidth + 24
        Layout.preferredHeight: 36
        radius: theme.radius
        color: current ? (theme.colors.selection || "transparent")
             : chipPointer.containsMouse ? Qt.alpha(theme.foreground, 0.08) : "transparent"
        border.width: 1
        border.color: current ? theme.accent : Qt.alpha(theme.foreground, 0.2)

        RowLayout {
            id: chipRow
            anchors.centerIn: parent
            spacing: 8
            Label {
                text: chip.name
                color: win.quiet
            }
            Label {
                visible: text !== ""
                text: chip.ratio
                color: theme.foreground
                font.bold: true
            }
        }
        MouseArea {
            id: chipPointer
            anchors.fill: parent
            hoverEnabled: true
            onClicked: chip.clicked()
        }
        ToolTip.visible: chipPointer.containsMouse && tip !== ""
        ToolTip.delay: 500
        ToolTip.text: tip
    }

    component Shade: Rectangle {
        color: Qt.alpha(theme.background, 0.72)
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Item {
                id: canvas
                objectName: "canvas"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                // A picture reads the same way in every language.
                LayoutMirroring.enabled: false
                LayoutMirroring.childrenInherit: true

                readonly property real pad: 28
                // Window pixels per image pixel.
                readonly property real zoom: backend.hasImage
                    ? Math.max(0.0001, Math.min((width - 2 * pad) / backend.imageSize.width,
                                                (height - 2 * pad) / backend.imageSize.height))
                    : 1

                Item {
                    id: picture
                    objectName: "picture"
                    visible: backend.hasImage
                    width: backend.imageSize.width * canvas.zoom
                    height: backend.imageSize.height * canvas.zoom
                    x: Math.round((canvas.width - width) / 2)
                    y: Math.round((canvas.height - height) / 2)

                    Image {
                        anchors.fill: parent
                        source: backend.previewUrl
                        cache: false
                        smooth: true
                        mipmap: true
                    }

                    Shade { width: parent.width; height: frame.y }
                    Shade { y: frame.y + frame.height; width: parent.width; height: parent.height - y }
                    Shade { y: frame.y; width: frame.x; height: frame.height }
                    Shade { x: frame.x + frame.width; y: frame.y; width: parent.width - x; height: frame.height }

                    Item {
                        id: frame
                        objectName: "frame"
                        x: backend.crop.x * canvas.zoom
                        y: backend.crop.y * canvas.zoom
                        width: backend.crop.width * canvas.zoom
                        height: backend.crop.height * canvas.zoom

                        // Thirds, to compose by while the crop moves.
                        Repeater {
                            model: pointer.pressed && pointer.grabbed ? [1, 2] : []
                            delegate: Item {
                                id: third
                                required property int modelData
                                anchors.fill: parent
                                Rectangle {
                                    x: third.width * third.modelData / 3
                                    width: 1
                                    height: third.height
                                    color: Qt.alpha(theme.accent, 0.5)
                                }
                                Rectangle {
                                    y: third.height * third.modelData / 3
                                    width: third.width
                                    height: 1
                                    color: Qt.alpha(theme.accent, 0.5)
                                }
                            }
                        }

                        Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                            border.color: theme.accent
                            border.width: 2
                        }

                        Repeater {
                            model: [[0, 0], [0.5, 0], [1, 0], [0, 0.5], [1, 0.5], [0, 1], [0.5, 1], [1, 1]]
                            delegate: Rectangle {
                                required property var modelData
                                width: 10
                                height: 10
                                x: frame.width * modelData[0] - width / 2
                                y: frame.height * modelData[1] - height / 2
                                radius: Math.min(4, theme.radius)
                                color: theme.accent
                                border.color: theme.background
                                border.width: 1
                            }
                        }
                    }
                }

                // One area reads the whole canvas, so an edge can be caught
                // from just outside the image too.
                MouseArea {
                    id: pointer
                    anchors.fill: parent
                    enabled: backend.hasImage
                    hoverEnabled: true

                    property int sideX: 0
                    property int sideY: 0
                    property bool inside: false
                    readonly property bool grabbed: inside || sideX !== 0 || sideY !== 0
                    property point start

                    function side(position, length) {
                        // A small crop keeps a middle to move it by.
                        const inner = Math.min(12, length / 4)
                        if (Math.abs(position) <= 12 && position <= inner)
                            return -1
                        if (Math.abs(position - length) <= 12 && position >= length - inner)
                            return 1
                        return 0
                    }

                    function aim(mouseX, mouseY) {
                        const x = mouseX - picture.x - frame.x
                        const y = mouseY - picture.y - frame.y
                        const near = x >= -12 && y >= -12 && x <= frame.width + 12 && y <= frame.height + 12
                        sideX = near ? side(x, frame.width) : 0
                        sideY = near ? side(y, frame.height) : 0
                        inside = x >= 0 && y >= 0 && x <= frame.width && y <= frame.height
                    }

                    cursorShape: sideX && sideY ? (sideX === sideY ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                               : sideX ? Qt.SizeHorCursor
                               : sideY ? Qt.SizeVerCursor
                               : !inside ? Qt.ArrowCursor
                               : pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor

                    onPressed: mouse => {
                        aim(mouse.x, mouse.y)
                        start = Qt.point(mouse.x, mouse.y)
                        backend.beginDrag()
                    }
                    onPositionChanged: mouse => {
                        if (!pressed) {
                            aim(mouse.x, mouse.y)
                            return
                        }
                        const dx = (mouse.x - start.x) / canvas.zoom
                        const dy = (mouse.y - start.y) / canvas.zoom
                        if (sideX || sideY)
                            backend.dragResize(sideX, sideY, dx, dy)
                        else if (inside)
                            backend.dragMove(dx, dy)
                    }
                    onReleased: mouse => aim(mouse.x, mouse.y)
                    onWheel: wheel => {
                        if (!pressed)
                            backend.scaleCrop(Math.pow(1.05, wheel.angleDelta.y / 120))
                    }
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    visible: !backend.hasImage
                    spacing: 20

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Drop an image to crop it")
                        font.pixelSize: 22
                    }
                    AccentButton {
                        objectName: "openButton"
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Open image")
                        onClicked: picker.openImage()
                    }
                }

                DropArea {
                    id: drop
                    anchors.fill: parent
                    onEntered: drag => drag.accepted = drag.hasUrls
                    onDropped: event => {
                        if (event.hasUrls) {
                            // Only ever copy: a move would have the source delete its file.
                            event.accept(Qt.CopyAction)
                            backend.open(event.urls[0])
                        }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 8
                    visible: drop.containsDrag
                    color: Qt.alpha(theme.accent, 0.12)
                    border.color: theme.accent
                    border.width: 2
                    radius: theme.radius
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: bar.stacked ? 104 : 60
                color: theme.colors.dark_background || theme.background

                GridLayout {
                    id: bar
                    objectName: "bar"
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    // The shapes get a row of their own when all won't fit in one.
                    readonly property bool stacked: width < shapes.implicitWidth + columnSpacing + actions.implicitWidth
                    columns: stacked ? 1 : 2
                    columnSpacing: 8
                    rowSpacing: 0

                    RowLayout {
                        id: shapes
                        spacing: 8

                        Repeater {
                            model: backend.displays
                            delegate: Chip {
                                required property var modelData
                                required property int index
                                objectName: "display" + index
                                name: modelData.name
                                ratio: modelData.ratio
                                current: backend.shape === 0 && index === backend.displayIndex
                                tip: (modelData.description + "  "
                                      + win.pixels(modelData.pixels.width, modelData.pixels.height)).trim()
                                onClicked: backend.selectDisplay(index)
                            }
                        }
                        Rectangle {
                            visible: backend.displays.length > 0
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: 20
                            color: Qt.alpha(theme.foreground, 0.2)
                        }
                        Chip {
                            objectName: "square"
                            name: qsTr("Square")
                            ratio: "1:1"
                            current: backend.shape === 1
                            onClicked: backend.selectShape(1)
                        }
                        Chip {
                            objectName: "custom"
                            name: qsTr("Custom")
                            current: backend.shape === 2
                            tip: qsTr("Crop to any shape")
                            onClicked: backend.selectShape(2)
                        }
                    }

                    RowLayout {
                        id: actions
                        spacing: 8

                        Label {
                            objectName: "status"
                            Layout.fillWidth: true
                            // A long message is cut short rather than asking for room.
                            Layout.preferredWidth: 120
                            Layout.leftMargin: 8
                            Layout.rightMargin: 8
                            elide: Text.ElideMiddle
                            textFormat: Text.PlainText
                            color: backend.problem ? (theme.colors.red || theme.foreground)
                                 : backend.savedName ? theme.accent : win.quiet
                            text: backend.problem ? win.problemText(backend.problem, backend.problemDetail)
                                : backend.backgroundDisplay ? qsTr("%1 is now the background on %2").arg(backend.savedName).arg(backend.backgroundDisplay)
                                : backend.savedName ? qsTr("Saved %1").arg(backend.savedName)
                                : backend.hasImage ? win.pixels(backend.output.width, backend.output.height) : ""
                        }

                        Button {
                            visible: backend.hasImage
                            text: qsTr("Open")
                            flat: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: picker.openImage()
                        }
                        Button {
                            objectName: "backgroundButton"
                            visible: backend.hasImage && backend.canSetBackground
                            enabled: !backend.busy && backend.shape === 0 && backend.displayIndex >= 0
                            text: qsTr("Set as background")
                            flat: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.setAsBackground()
                        }
                        AccentButton {
                            objectName: "saveButton"
                            visible: backend.hasImage
                            enabled: !backend.busy && backend.crop.width > 0
                            text: qsTr("Save")
                            onClicked: backend.save()
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        // Material dims a dark window with a pale veil.
        Overlay.modal: Rectangle { color: Qt.alpha(theme.background, 0.7) }
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection || theme.foreground
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "O", action: qsTr("Open image") },
                    { keys: "Space", action: qsTr("Save the crop as a new image") },
                    { keys: "B", action: qsTr("Save the crop and set it as the display's background") },
                    { keys: "1–9, Tab", action: qsTr("Choose the display") },
                    { keys: "S", action: qsTr("Crop to a square") },
                    { keys: "C", action: qsTr("Crop to any shape") },
                    { keys: "← ↑ ↓ →", action: qsTr("Move the crop") },
                    { keys: "Shift + ← ↑ ↓ →", action: qsTr("Move the crop by one pixel") },
                    { keys: "+ / −", action: qsTr("Resize the crop") },
                    { keys: "R", action: qsTr("Reset the crop") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 130
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
