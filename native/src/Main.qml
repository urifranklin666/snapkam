import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Effects
import QtQuick.Layouts
import QtMultimedia

ApplicationWindow {
    id: window
    visible: true
    width: 1280
    height: 780
    minimumWidth: 760
    minimumHeight: 480
    title: backend.lensName.length > 0 ? qsTr("%1 · SnapKam").arg(backend.lensName) : qsTr("SnapKam")
    Material.theme: window.dark ? Material.Dark : Material.Light
    Material.accent: backend.accent
    Material.background: window.raised
    color: window.ground
    font.family: face.status === FontLoader.Ready ? face.name : "sans-serif"
    font.pixelSize: 13

    FontLoader { id: face; source: "qrc:/fonts/Bricolage.ttf" }

    // ---- Colours ----
    // The browser takes the desktop theme's background, text and accent colours; every other
    // shade is a step between the first two. The picture's side is always dark.
    function mix(a, b, t) {
        const from = Qt.color(a), to = Qt.color(b)
        return Qt.rgba(from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t, from.b + (to.b - from.b) * t, 1)
    }
    function light(c) {
        const color = Qt.color(c)
        return 0.299 * color.r + 0.587 * color.g + 0.114 * color.b
    }
    readonly property color ground: backend.ground
    readonly property bool dark: light(ground) < 0.5
    readonly property color ink: mix(dark ? "#ffffff" : "#0c0c0e", backend.tint, 0.1)
    readonly property color panel: mix(ground, ink, 0.035)
    readonly property color raised: mix(ground, ink, 0.09)
    readonly property color line: mix(ground, ink, 0.15)
    readonly property color quiet: mix(ground, ink, 0.58)
    // Text that reads on the accent colour, whichever theme chose it.
    readonly property color onAccent: light(backend.accent) > 0.6 ? "#111316" : "#ffffff"
    readonly property color live: "#4ade80"

    // ---- What the browser shows ----
    // tab: "home" (favourites, recent, kinds, a few to try), "favorites" or "all".
    // kind: under "all", one kind of Lens, or "" for every kind.
    property string tab: "home"
    property string kind: ""
    property bool hidePartial: false
    property bool browserShown: true
    property int sourceIndex: 0
    readonly property string query: search.text.trim().toLowerCase()
    readonly property var kinds: [
        { key: "mask", label: qsTr("Masks") },
        { key: "3d", label: qsTr("3D") },
        { key: "warp", label: qsTr("Warps") },
        { key: "eyes", label: qsTr("Eyes") },
        { key: "overlay", label: qsTr("Overlays") },
        { key: "filter", label: qsTr("Filters") }
    ]
    // The Lenses the user may be offered at all.
    readonly property var offered: hidePartial ? backend.lenses.filter(lens => lens.complete) : backend.lenses
    readonly property var kindCounts: {
        const counts = {}
        for (const lens of offered)
            for (const tag of lens.tags)
                counts[tag] = (counts[tag] || 0) + 1
        return counts
    }
    // One Lens to stand for each kind on the home page, no Lens twice.
    readonly property var kindFaces: {
        const faces = {}, used = {}
        for (const entry of kinds) {
            const of = offered.filter(lens => lens.complete && lens.tags.indexOf(entry.key) >= 0 && !used[lens.id])
            if (of.length > 0) {
                const lens = of[Math.floor(of.length * 0.38)]
                faces[entry.key] = lens.thumbnail
                used[lens.id] = true
            }
        }
        return faces
    }
    readonly property var favoriteLenses: byIds(backend.favoriteIds)
    readonly property var recentLenses: byIds(backend.recentIds)
    readonly property var currentLens: backend.lenses.find(lens => lens.path === backend.lensPath)
    readonly property bool currentFavorite: currentLens !== undefined && backend.favoriteIds.indexOf(currentLens.id) >= 0
    readonly property bool searching: query.length > 0 && tab !== "discover"
    // Discover: Jaku's Lens archive, searched instead of the local catalog.
    readonly property bool discovering: tab === "discover"
    property bool discoverStarted: false
    property var previewLens: null
    property var removingLens: null
    // True from the moment a drag begins until the next press, so a drag does not
    // also count as a tap.
    property bool touchMoved: false
    // What the Discover test hooks asked for once the results are in.
    property string pendingDiscoverAction: discoverAction
    readonly property bool atHome: tab === "home" && !searching
    readonly property bool atEffects: tab === "effects" && !searching
    onTabChanged: if (tab === "discover" && !discoverStarted) {
        discoverStarted = true
        backend.discover.loadCategories()
        backend.discover.top()
    }
    readonly property var wheres: [qsTr("Everything"), qsTr("Person"), qsTr("Background")]
    readonly property var shownLenses: {
        if (searching)
            return offered.filter(lens => (lens.name + " " + lens.creator).toLowerCase().indexOf(query) >= 0)
        if (tab === "home" || tab === "effects")
            return []
        if (tab === "favorites")
            return favoriteLenses
        return kind.length > 0 ? offered.filter(lens => lens.tags.indexOf(kind) >= 0) : offered
    }
    property var picks: []

    // The catalog Lenses with these IDs, in the IDs' order.
    function byIds(ids) {
        const known = {}
        for (const lens of backend.lenses)
            known[lens.id] = lens
        return ids.map(id => known[id]).filter(lens => lens !== undefined)
    }
    // A position in the picture, in the coordinates a Lens's touch events take.
    function sendTouch(point, phase) {
        const shown = preview.contentRect
        if (shown.width <= 0 || shown.height <= 0)
            return
        backend.touchLens((point.x - shown.x) / shown.width, (point.y - shown.y) / shown.height, phase)
    }

    function wear(lens) {
        if (lens.path === backend.lensPath)
            backend.clearLens()
        else
            backend.loadLens(lens.path, lens.name)
    }
    function browse(kindKey) {
        search.text = ""
        kind = kindKey
        tab = "all"
    }
    // A few Lenses to try: ones that draw completely, picked at random.
    function shuffle() {
        const pool = backend.lenses.filter(lens => lens.complete)
        const chosen = []
        while (chosen.length < 6 && pool.length > 0)
            chosen.push(pool.splice(Math.floor(Math.random() * pool.length), 1)[0])
        picks = chosen
    }
    function surprise() {
        const from = shownLenses.length > 0 ? shownLenses : backend.lenses
        const pool = from.filter(lens => lens.complete && lens.path !== backend.lensPath)
        if (pool.length > 0) {
            const lens = pool[Math.floor(Math.random() * pool.length)]
            backend.loadLens(lens.path, lens.name)
        }
    }

    Settings {
        category: "interface"
        property alias hidePartial: window.hidePartial
        property alias browserShown: window.browserShown
    }

    // ---- Parts used more than once ----

    // A picture with rounded corners: a frame in the surrounding colour covers the square ones.
    component Thumb: Item {
        id: thumb
        property url source
        property real radius: 12
        property color surround: window.panel
        property string initial: ""
        Rectangle { anchors.fill: parent; radius: thumb.radius; color: window.raised }
        Label {
            anchors.centerIn: parent
            text: thumb.initial
            font.pixelSize: Math.round(thumb.height * 0.3)
            font.weight: Font.Bold
            color: window.ink
            opacity: 0.18
        }
        Image {
            anchors.fill: parent
            source: thumb.source
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: 256
            sourceSize.height: 256
            opacity: status === Image.Ready ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 160 } }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -6
            radius: thumb.radius + 6
            color: "transparent"
            border.width: 6
            border.color: thumb.surround
        }
    }

    component Chip: AbstractButton {
        id: chip
        property bool selected: false
        property string count: ""
        implicitHeight: 28
        implicitWidth: chipRow.implicitWidth + 22
        hoverEnabled: true
        background: Rectangle {
            radius: height / 2
            color: chip.selected ? Qt.alpha(Material.accent, 0.2) : chip.hovered ? window.raised : "transparent"
            border.width: chip.visualFocus ? 2 : 1
            border.color: chip.selected || chip.visualFocus ? Material.accent : window.line
        }
        contentItem: Item {
            Row {
                id: chipRow
                anchors.centerIn: parent
                spacing: 6
                Label {
                    id: chipName
                    text: chip.text
                    font.pixelSize: 12
                    font.weight: chip.selected ? Font.DemiBold : Font.Normal
                    color: window.ink
                }
                Label {
                    visible: chip.count.length > 0
                    text: chip.count
                    font.pixelSize: 11
                    anchors.baseline: chipName.baseline
                    color: window.quiet
                }
            }
        }
    }

    component LensTile: Item {
        id: cell
        required property var lens
        property real side: 120
        // Shown as the keyboard's place in a grid that moves through its tiles itself.
        property bool marked: false
        readonly property bool current: lens.path === backend.lensPath
        readonly property bool favorite: backend.favoriteIds.indexOf(lens.id) >= 0
        width: side
        height: side + 30
        Accessible.role: Accessible.Button
        Accessible.name: lens.name
        Keys.onReturnPressed: window.wear(lens)
        Keys.onSpacePressed: window.wear(lens)

        Item {
            id: tile
            x: 4
            y: 4
            width: cell.side - 8
            height: width
            scale: press.pressed ? 0.97 : 1
            Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }

            Thumb {
                anchors.fill: parent
                source: cell.lens.thumbnail
                initial: cell.lens.name.charAt(0).toUpperCase()
            }
            Rectangle {
                anchors.fill: parent
                radius: 12
                color: "transparent"
                border.width: cell.current || cell.activeFocus || cell.marked ? 3 : 1
                border.color: cell.current ? Material.accent
                              : cell.activeFocus || cell.marked ? window.ink
                              : hover.hovered ? Qt.alpha(window.ink, 0.5) : Qt.alpha(window.ink, 0.08)
            }
            // A Lens the engine draws only partly.
            Rectangle {
                visible: !cell.lens.complete
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 7
                width: partLabel.implicitWidth + 12
                height: 18
                radius: 9
                color: "#d9101114"
                Label {
                    id: partLabel
                    anchors.centerIn: parent
                    text: qsTr("partial")
                    font.pixelSize: 10
                    color: "#ffcf70"
                }
                HoverHandler { id: partHover }
                ToolTip.visible: partHover.hovered
                ToolTip.text: qsTr("The engine cannot draw every part of this Lens yet.")
            }
            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.margins: 6
                visible: hover.hovered || cell.current
                width: 26
                height: 26
                radius: 13
                color: removeHover.hovered ? "#f0101114" : "#a6101114"
                Label {
                    anchors.centerIn: parent
                    text: "✕"
                    font.pixelSize: 13
                    color: "white"
                }
                HoverHandler { id: removeHover }
                TapHandler { onTapped: { window.removingLens = cell.lens; removeLensDialog.open() } }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Remove from the library")
            }
            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                visible: hover.hovered || cell.favorite
                width: 26
                height: 26
                radius: 13
                color: starHover.hovered ? "#f0101114" : "#a6101114"
                Label {
                    anchors.centerIn: parent
                    text: cell.favorite ? "★" : "☆"
                    font.pixelSize: 15
                    color: cell.favorite ? Material.accent : "white"
                }
                HoverHandler { id: starHover }
                TapHandler { onTapped: backend.toggleFavorite(cell.lens.id) }
                Accessible.role: Accessible.Button
                Accessible.name: cell.favorite ? qsTr("Remove from favorites") : qsTr("Add to favorites")
            }
            HoverHandler { id: hover }
            TapHandler {
                id: press
                onTapped: window.wear(cell.lens)
            }
        }
        Label {
            anchors.top: tile.bottom
            anchors.topMargin: 5
            x: 6
            width: parent.width - 12
            text: cell.lens.name
            elide: Text.ElideRight
            font.pixelSize: 12
            font.weight: cell.current ? Font.DemiBold : Font.Normal
            color: cell.current ? Material.accent : window.ink
            opacity: cell.current ? 1 : 0.86
        }
    }

    // One effect to pick, as a tile in the Effects grid; its number is its place in the stack.
    component EffectRow: AbstractButton {
        id: row
        required property var effect
        // Its place in the stack, from 0; -1 when it is off.
        readonly property int place: backend.effectLayers.findIndex(layer => layer.id === effect.id)
        readonly property bool on: place >= 0
        readonly property bool full: !on && backend.effectLayers.length >= backend.mostEffects
        height: 36
        hoverEnabled: true
        opacity: full ? 0.45 : 1
        onClicked: if (!full) backend.toggleEffect(effect.id)
        ToolTip.visible: full && hovered
        ToolTip.text: qsTr("%1 effects at most. Turn one off first.").arg(backend.mostEffects)
        Accessible.name: effect.name
        Accessible.checkable: true
        Accessible.checked: on
        background: Rectangle {
            radius: 10
            color: row.on ? Qt.alpha(Material.accent, 0.2) : row.hovered ? window.raised : "transparent"
            border.width: row.visualFocus ? 2 : 1
            border.color: row.on || row.visualFocus ? Material.accent : window.line
        }
        contentItem: RowLayout {
            spacing: 6
            Label {
                Layout.leftMargin: 12
                Layout.rightMargin: row.on ? 0 : 12
                Layout.fillWidth: true
                text: row.effect.name
                elide: Text.ElideRight
                font.pixelSize: 13
                font.weight: row.on ? Font.DemiBold : Font.Normal
                color: window.ink
            }
            Rectangle {
                Layout.rightMargin: 8
                visible: row.on
                implicitWidth: 20
                implicitHeight: 20
                radius: 10
                color: Material.accent
                Label {
                    anchors.centerIn: parent
                    text: String(row.place + 1)
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    color: window.onAccent
                }
            }
        }
    }

    component SectionTitle: RowLayout {
        id: section
        property alias text: title.text
        property string action: ""
        signal acted()
        width: parent ? parent.width : 0
        height: 34
        spacing: 8
        Label {
            id: title
            Layout.leftMargin: 4
            Layout.alignment: Qt.AlignBottom
            bottomPadding: 4
            font.pixelSize: 16
            font.weight: Font.DemiBold
            font.variableAxes: { "wdth": 88 }
            color: window.ink
        }
        Item { Layout.fillWidth: true }
        AbstractButton {
            id: link
            visible: section.action.length > 0
            Layout.alignment: Qt.AlignBottom
            Layout.rightMargin: 4
            hoverEnabled: true
            onClicked: section.acted()
            contentItem: Label {
                text: section.action
                bottomPadding: 5
                font.pixelSize: 12
                font.underline: link.visualFocus
                color: link.hovered || link.visualFocus ? Material.accent : window.quiet
            }
        }
    }

    // A control that floats on the picture.
    component StageButton: AbstractButton {
        id: stageButton
        property bool round: false
        property color edge: "#26ffffff"
        property color fill: "#8c000000"
        implicitHeight: 36
        implicitWidth: round ? 36 : stageLabel.implicitWidth + 28
        hoverEnabled: true
        font.pixelSize: 13
        onHoveredChanged: stage.held += hovered ? 1 : -1
        background: Rectangle {
            radius: height / 2
            color: stageButton.hovered || stageButton.down ? "#d9000000" : stageButton.fill
            border.width: stageButton.visualFocus ? 2 : 1
            border.color: stageButton.visualFocus ? "white" : stageButton.edge
        }
        contentItem: Label {
            id: stageLabel
            text: stageButton.text
            font: stageButton.font
            color: "white"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ---- The picture ----
        // It fills its side of the window; the space the picture leaves takes the picture's own
        // colours, blurred. Controls float on it and step back when the pointer rests.
        Rectangle {
            id: stage
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "black"
            clip: true

            property bool awake: true
            // How many of the floating controls the pointer is on.
            property int held: 0
            readonly property bool shown: awake || held > 0 || settingsMenu.visible || sourceMenu.visible || backend.importing
            function wake(time) {
                awake = true
                doze.interval = time || 2800
                doze.restart()
            }
            Timer { id: doze; interval: 6000; running: true; onTriggered: stage.awake = false }
            HoverHandler {
                onPointChanged: stage.wake()
                onHoveredChanged: if (!hovered) stage.wake(900)
            }
            Connections {
                target: backend
                function onLensChanged() { stage.wake(4500) }
                function onImportChanged() { stage.wake(4500) }
                function onStatusChanged() { stage.wake(4500) }
                function onEffectChanged() { stage.wake(4500) }
                function onEffectStatusChanged() { stage.wake(8000) }
            }

            ShaderEffectSource {
                id: glow
                anchors.fill: parent
                visible: false
                sourceItem: preview
                sourceRect: preview.contentRect.width > 0 ? preview.contentRect : Qt.rect(0, 0, preview.width, preview.height)
                textureSize: Qt.size(96, 54)
                smooth: true
            }
            MultiEffect {
                anchors.fill: parent
                anchors.margins: -40
                source: glow
                blurEnabled: true
                blur: 1
                blurMax: 64
                brightness: -0.28
                saturation: 0.25
            }
            VideoOutput {
                id: preview
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectFit
            }
            // A drag is a raw touch (TouchStart, TouchMove, TouchEnd); a click
            // without a drag stays a tap, with the script's TapEvent.
            DragHandler {
                id: lensTouch
                // Report the pointer only: no target means the stage itself is not dragged.
                target: null
                onActiveChanged: {
                    if (active) {
                        window.touchMoved = true
                        sendTouch(centroid.pressPosition, 0)
                    } else {
                        sendTouch(centroid.position, 2)
                    }
                }
                onCentroidChanged: if (active) sendTouch(centroid.position, 1)
            }
            TapHandler {
                onPressedChanged: if (pressed) window.touchMoved = false
                onTapped: eventPoint => {
                    if (window.touchMoved)
                        return
                    const shown = preview.contentRect
                    if (shown.width > 0 && shown.height > 0)
                        backend.tapLens((eventPoint.position.x - shown.x) / shown.width,
                                        (eventPoint.position.y - shown.y) / shown.height)
                    if (backend.lensLook.length > 0)
                        backend.nextLensLook()
                    stage.wake()
                }
            }

            // Shade behind the floating controls, so they read on any picture.
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 110
                opacity: stage.shown ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 260 } }
                gradient: Gradient {
                    GradientStop { position: 0; color: "#a6000000" }
                    GradientStop { position: 1; color: "#00000000" }
                }
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Math.min(parent.height * 0.5, nameplate.height + 110)
                opacity: stage.shown ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 260 } }
                gradient: Gradient {
                    GradientStop { position: 0; color: "#00000000" }
                    GradientStop { position: 1; color: "#c7000000" }
                }
            }

            // Seen while the controls are away: other apps are getting this picture.
            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 16
                visible: opacity > 0
                opacity: backend.publishing && !stage.shown ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 260 } }
                width: 14
                height: 14
                radius: 7
                color: "#8c000000"
                Rectangle { anchors.centerIn: parent; width: 8; height: 8; radius: 4; color: window.live }
            }

            RowLayout {
                id: topBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 16
                spacing: 8
                visible: opacity > 0
                opacity: stage.shown ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 260 } }

                Label {
                    visible: stage.width >= 620
                    text: "SnapKam"
                    font.pixelSize: 19
                    font.weight: Font.ExtraBold
                    font.variableAxes: { "wdth": 78 }
                    color: "white"
                    rightPadding: 8
                }
                StageButton {
                    id: sourceButton
                    Layout.maximumWidth: 260
                    Layout.minimumWidth: 80
                    Layout.fillWidth: implicitWidth > 260
                    text: (backend.sources[window.sourceIndex] || qsTr("Camera")) + "  ▾"
                    contentItem: Label {
                        text: sourceButton.text
                        font: sourceButton.font
                        color: "white"
                        elide: Text.ElideMiddle
                        leftPadding: 14
                        rightPadding: 14
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: sourceMenu.open()
                    Accessible.name: qsTr("Camera source")
                    Menu {
                        id: sourceMenu
                        y: parent.height + 6
                        Repeater {
                            model: backend.sources
                            MenuItem {
                                required property string modelData
                                required property int index
                                text: modelData
                                checkable: true
                                checked: index === window.sourceIndex
                                onTriggered: { window.sourceIndex = index; backend.selectSource(index) }
                            }
                        }
                    }
                }
                Item { Layout.fillWidth: true; Layout.minimumWidth: 0 }
                // The virtual camera: one button that says what is happening.
                StageButton {
                    id: outputButton
                    implicitWidth: outputRow.implicitWidth + 30
                    onClicked: backend.toggleOutput()
                    fill: backend.publishing ? "#cc0f2a1c" : "#8c000000"
                    edge: backend.publishing ? "#3fbf78" : "#26ffffff"
                    Accessible.name: backend.publishing ? qsTr("Stop virtual camera") : qsTr("Start virtual camera")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: backend.windowsCamera
                                  ? (backend.outputDevice.length === 0 ? qsTr("The SnapKam camera is not installed. Reinstall SnapKam.")
                                     : backend.publishing ? qsTr("Other apps see this picture as the “SnapKam” camera. Click to stop.")
                                     : qsTr("Send the picture to the “SnapKam” camera for other apps to use"))
                                  : backend.outputDevice.length === 0 ? qsTr("No virtual camera device found. Choose one under “Virtual camera device” in the menu.")
                                  : backend.publishing ? qsTr("Other apps see this picture on %1. Click to stop.").arg(backend.outputDevice)
                                  : qsTr("Send the picture to %1 for other apps to use").arg(backend.outputDevice)
                    contentItem: Item {
                        Row {
                            id: outputRow
                            anchors.centerIn: parent
                            spacing: 8
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 9
                                height: 9
                                radius: 5
                                color: backend.publishing ? window.live : "#8a8f98"
                            }
                            Label {
                                text: backend.publishing ? (stage.width >= 560 ? qsTr("Virtual camera on") : qsTr("On"))
                                                         : (stage.width >= 560 ? qsTr("Start virtual camera") : qsTr("Start"))
                                font.pixelSize: 13
                                color: backend.publishing ? "#c9f7dc" : "white"
                            }
                        }
                    }
                }
                StageButton {
                    round: true
                    text: "⋮"
                    font.pixelSize: 18
                    onClicked: settingsMenu.open()
                    Accessible.name: qsTr("More")
                    Menu {
                        id: settingsMenu
                        y: parent.height + 6
                        MenuItem { text: qsTr("Import Lens file…"); enabled: !backend.importing; onTriggered: lensDialog.open() }
                        MenuItem { text: qsTr("Choose photo…"); visible: backend.lensNeedsPhoto; enabled: !backend.importing; onTriggered: photoDialog.open() }
                        MenuItem { text: qsTr("Import from Snapchat link…"); enabled: !backend.importing; onTriggered: linkDialog.open() }
                        MenuItem {
                            text: qsTr("Remove Lens…")
                            enabled: window.currentLens !== undefined && !backend.importing
                            onTriggered: { window.removingLens = window.currentLens; removeLensDialog.open() }
                        }
                        MenuSeparator {}
                        MenuItem {
                            text: qsTr("Hide Lenses that draw only partly")
                            checkable: true
                            checked: window.hidePartial
                            onTriggered: window.hidePartial = checked
                        }
                        // On Windows there is one camera, the installer's: nothing to choose.
                        MenuItem {
                            text: qsTr("Virtual camera device…")
                            visible: !backend.windowsCamera
                            height: visible ? implicitHeight : 0
                            enabled: !backend.publishing
                            onTriggered: deviceDialog.open()
                        }
                    }
                }
                StageButton {
                    round: true
                    text: window.browserShown ? "⟩" : "⟨"
                    font.pixelSize: 16
                    onClicked: window.browserShown = !window.browserShown
                    Accessible.name: window.browserShown ? qsTr("Hide the Lens browser") : qsTr("Show the Lens browser")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: window.browserShown ? qsTr("Hide the Lens browser (Ctrl+B)") : qsTr("Show the Lens browser (Ctrl+B)")
                }
            }

            // What is being worn, said large, and the ways out of it.
            RowLayout {
                id: nameplate
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 22
                anchors.bottomMargin: 18
                spacing: 10
                visible: opacity > 0
                opacity: stage.shown ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 260 } }

                readonly property bool wearing: backend.lensName.length > 0

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignBottom
                    spacing: 1
                    Label {
                        Layout.fillWidth: true
                        text: backend.importing ? qsTr("Loading…")
                              : nameplate.wearing ? backend.lensName
                              : backend.effectName.length > 0 ? backend.effectName : qsTr("No Lens on")
                        font.pixelSize: stage.width >= 620 ? 34 : 26
                        font.weight: Font.Bold
                        font.variableAxes: { "wdth": 82, "opsz": 36 }
                        font.letterSpacing: -0.4
                        color: "white"
                        opacity: nameplate.wearing || backend.importing || backend.effectName.length > 0 ? 1 : 0.75
                        elide: Text.ElideRight
                        style: Text.Raised
                        styleColor: "#66000000"
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: backend.importing ? ""
                              : !nameplate.wearing && backend.effectName.length > 0 ? qsTr("Click the picture to give the effects a new roll.")
                              : !nameplate.wearing ? (window.browserShown ? qsTr("Pick one from the browser, or press Ctrl+R for a surprise.")
                                                                          : qsTr("Press Ctrl+B to open the browser, or Ctrl+R for a surprise."))
                              : backend.lensCreator.length > 0 ? qsTr("by %1").arg(backend.lensCreator) : ""
                        font.pixelSize: 13
                        color: "#d9ffffff"
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.topMargin: 6
                        visible: nameplate.wearing && !backend.importing
                        text: backend.lensLook.length > 0 ? qsTr("Click the picture to change look. Now: %1").arg(backend.lensLook)
                                                          : qsTr("Click the picture: some Lenses react to a tap.")
                        font.pixelSize: 12
                        color: "#a6ffffff"
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: nameplate.wearing && backend.effectName.length > 0
                        text: qsTr("With %1.").arg(backend.effectName)
                        font.pixelSize: 12
                        color: "#a6ffffff"
                        elide: Text.ElideRight
                    }
                    Repeater {
                        model: [backend.effectStatus, backend.importStatus, backend.status, backend.faceStatus].filter(value => value.length > 0)
                        Label {
                            required property string modelData
                            Layout.fillWidth: true
                            text: modelData
                            font.pixelSize: 12
                            color: "#a6ffffff"
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                    }
                    // Controls that only the CPU renderer has.
                    RowLayout {
                        visible: !backend.gpuEngine
                        Layout.fillWidth: true
                        Layout.maximumWidth: 520
                        spacing: 10
                        Label { text: qsTr("Retouch"); color: "white"; font.pixelSize: 12 }
                        Slider {
                            Layout.fillWidth: true
                            from: 0
                            to: 1
                            value: backend.retouchIntensity
                            onMoved: backend.retouchIntensity = value
                            Accessible.name: qsTr("Retouch intensity")
                        }
                        Label { visible: backend.hasColorLut; text: qsTr("Color grade"); color: "white"; font.pixelSize: 12 }
                        Slider {
                            visible: backend.hasColorLut
                            Layout.fillWidth: true
                            from: 0
                            to: 1
                            value: 1
                            onMoved: backend.colorIntensity = value
                            Accessible.name: qsTr("Color grade intensity")
                        }
                    }
                }
                BusyIndicator {
                    Layout.alignment: Qt.AlignBottom
                    visible: backend.importing
                    running: visible
                    implicitWidth: 36
                    implicitHeight: 36
                }
                StageButton {
                    Layout.alignment: Qt.AlignBottom
                    visible: nameplate.wearing && !backend.importing && window.currentLens !== undefined
                    round: true
                    text: window.currentFavorite ? "★" : "☆"
                    font.pixelSize: 17
                    contentItem: Label {
                        text: parent.text
                        font: parent.font
                        color: window.currentFavorite ? Material.accent : "white"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: backend.toggleFavorite(window.currentLens.id)
                    Accessible.name: window.currentFavorite ? qsTr("Remove from favorites") : qsTr("Add to favorites")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: Accessible.name
                }
                StageButton {
                    Layout.alignment: Qt.AlignBottom
                    visible: nameplate.wearing && !backend.importing
                    text: qsTr("Take off")
                    onClicked: backend.clearLens()
                }
            }
            // The client's hint caption ("OPEN YOUR MOUTH"), asked for by the Lens.
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Math.max(100, nameplate.height + 42)
                visible: backend.lensHintVisible
                radius: 14
                color: "#c4101114"
                border.width: 1
                border.color: "#33ffffff"
                implicitWidth: hintLabel.implicitWidth + 36
                implicitHeight: hintLabel.implicitHeight + 20
                Label {
                    id: hintLabel
                    anchors.centerIn: parent
                    text: backend.lensHint
                    color: "white"
                    font.pixelSize: 22
                    font.weight: Font.Bold
                    font.letterSpacing: 0.6
                    style: Text.Raised
                    styleColor: "#99000000"
                }
            }
            // A Lens that paints with the user's picture asks for one here.
            Chip {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: 92
                visible: backend.lensNeedsPhoto && !backend.lensPhotoPicked
                text: qsTr("Choose a photo…")
                selected: true
                implicitHeight: 36
                onClicked: photoDialog.open()
            }
        }

        // ---- The Lens browser ----
        Rectangle {
            visible: window.browserShown
            Layout.preferredWidth: Math.round(Math.min(430, Math.max(280, window.width * 0.36)))
            Layout.fillHeight: true
            color: window.panel

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 14
                anchors.bottomMargin: 0
                spacing: 10

                // Face effects need the face model, fetched once (tools/fetch_snap_resources.py);
                // builds without their own resources also fetch Snap Camera's.
                Rectangle {
                    visible: !backend.lensResourcesReady
                    Layout.fillWidth: true
                    Layout.preferredHeight: resourceColumn.implicitHeight + 24
                    radius: 12
                    color: window.raised
                    ColumnLayout {
                        id: resourceColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 8
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: window.ink
                            font.pixelSize: 13
                            text: qsTr("Face effects need a one-time download of the face model. Effects that do not follow a face work without it.")
                        }
                        ProgressBar {
                            Layout.fillWidth: true
                            visible: backend.fetchingResources
                            indeterminate: backend.resourceProgress < 0
                            value: Math.max(0, backend.resourceProgress)
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: backend.resourceStatus.length > 0
                            wrapMode: Text.WordWrap
                            color: window.quiet
                            font.pixelSize: 12
                            text: backend.resourceStatus
                        }
                        RowLayout {
                            spacing: 8
                            Chip {
                                visible: !backend.fetchingResources
                                selected: true
                                implicitHeight: 32
                                text: backend.resourceStatus.length > 0 ? qsTr("Try again") : qsTr("Download")
                                onClicked: backend.fetchLensResources()
                            }
                            Chip {
                                visible: backend.fetchingResources
                                implicitHeight: 32
                                text: qsTr("Stop")
                                onClicked: backend.cancelLensResources()
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    // Search, with its own way out.
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        radius: 20
                        color: window.raised
                        border.width: search.activeFocus ? 2 : 0
                        border.color: Material.accent
                        Label {
                            id: glass
                            anchors.left: parent.left
                            anchors.leftMargin: 14
                            anchors.verticalCenter: parent.verticalCenter
                            text: "⌕"
                            font.pixelSize: 19
                            color: window.quiet
                        }
                        TextInput {
                            id: search
                            anchors.left: glass.right
                            anchors.leftMargin: 8
                            anchors.right: clear.left
                            anchors.verticalCenter: parent.verticalCenter
                            color: window.ink
                            selectionColor: Material.accent
                            selectedTextColor: window.onAccent
                            font.family: window.font.family
                            font.pixelSize: 14
                            clip: true
                            selectByMouse: true
                            Accessible.name: hint.text
                            Keys.onEscapePressed: { text = ""; focus = false; if (window.discovering) backend.discover.top() }
                            // Enter wears the first Lens found, or searches Jaku's archive; Down goes into the results.
                            Keys.onReturnPressed: {
                                if (window.discovering) {
                                    if (text.trim().length > 0) backend.discover.search(text)
                                    else backend.discover.top()
                                } else if (window.searching && window.shownLenses.length > 0) {
                                    window.wear(window.shownLenses[0])
                                }
                            }
                            Keys.onDownPressed: {
                                if (window.discovering && discoverGrid.count > 0) discoverGrid.forceActiveFocus()
                                else if (!window.atHome && grid.count > 0) grid.forceActiveFocus()
                            }
                            onTextChanged: if (window.discovering) discoverTyping.restart()
                            Label {
                                id: hint
                                visible: search.text.length === 0
                                text: window.discovering ? qsTr("Search Jaku's Lens archive") : qsTr("Search %1 Lenses").arg(window.offered.length)
                                font.pixelSize: 14
                                color: window.quiet
                            }
                        }
                        ToolButton {
                            id: clear
                            anchors.right: parent.right
                            anchors.rightMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            visible: search.text.length > 0
                            width: visible ? 32 : 8
                            height: 32
                            text: "✕"
                            onClicked: { search.text = ""; if (window.discovering) backend.discover.top() }
                            Accessible.name: qsTr("Clear the search")
                        }
                    }
                    RoundButton {
                        implicitWidth: 40
                        implicitHeight: 40
                        flat: true
                        text: "✦"
                        font.pixelSize: 18
                        onClicked: window.surprise()
                        Accessible.name: qsTr("Surprise me")
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: qsTr("Surprise me (Ctrl+R)")
                    }
                }

                Timer {
                    id: discoverTyping
                    interval: 500
                    repeat: false
                    onTriggered: if (window.discovering) {
                        if (search.text.trim().length > 0) backend.discover.search(search.text)
                        else backend.discover.top()
                    }
                }

                // Where to look: a line under the place in use slides between them.
                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    visible: !window.searching
                    Flickable {
                        id: tabStrip
                        width: parent.width
                        height: 34
                        contentWidth: Math.max(width, tabs.x + tabs.width)
                        clip: true
                        flickableDirection: Flickable.HorizontalFlick
                    Row {
                        id: tabs
                        x: 4
                        spacing: window.width >= 360 ? 20 : 12
                        Repeater {
                            model: [
                                { key: "home", label: qsTr("Home"), count: "" },
                                { key: "favorites", label: qsTr("Favorites"), count: window.favoriteLenses.length > 0 ? String(window.favoriteLenses.length) : "" },
                                { key: "effects", label: qsTr("Effects"), count: "" },
                                { key: "all", label: qsTr("All Lenses"), count: String(window.offered.length) },
                                { key: "discover", label: qsTr("Discover"), count: "" }
                            ]
                            AbstractButton {
                                id: tabButton
                                required property var modelData
                                readonly property bool selected: window.tab === modelData.key
                                height: 32
                                implicitWidth: tabRow.implicitWidth
                                hoverEnabled: true
                                onClicked: window.tab = modelData.key
                                Accessible.name: modelData.label
                                contentItem: Item {
                                    Row {
                                        id: tabRow
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 5
                                        Label {
                                            id: tabName
                                            text: tabButton.modelData.label
                                            font.pixelSize: 14
                                            font.weight: Font.DemiBold
                                            font.underline: tabButton.visualFocus
                                            color: tabButton.selected || tabButton.hovered ? window.ink : window.quiet
                                        }
                                        Label {
                                            visible: text.length > 0
                                            text: tabButton.modelData.count
                                            font.pixelSize: 11
                                            anchors.baseline: tabName.baseline
                                            color: window.quiet
                                        }
                                    }
                                }
                            }
                        }
                    }
                    }
                    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: window.line }
                    Rectangle {
                        readonly property Item under: tabs.children[["home", "favorites", "effects", "all", "discover"].indexOf(window.tab)] || null
                        anchors.bottom: parent.bottom
                        x: under ? tabStrip.contentX + tabs.x + under.x : 0
                        width: under ? under.width : 0
                        height: 2
                        radius: 1
                        color: Material.accent
                        Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                        Behavior on width { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    visible: window.tab === "all" && !window.searching
                    spacing: 6
                    Chip { text: qsTr("Every kind"); selected: window.kind === ""; onClicked: window.kind = "" }
                    Repeater {
                        model: window.kinds
                        Chip {
                            required property var modelData
                            visible: (window.kindCounts[modelData.key] || 0) > 0
                            text: modelData.label
                            count: String(window.kindCounts[modelData.key] || 0)
                            selected: window.kind === modelData.key
                            onClicked: window.kind = modelData.key
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    visible: window.discovering
                    spacing: 6
                    Chip {
                        text: qsTr("Popular")
                        selected: backend.discover.shelf === ""
                        onClicked: backend.discover.top()
                    }
                    Repeater {
                        model: backend.discover.categories.filter(shelf => shelf.count > 0)
                        Chip {
                            required property var modelData
                            text: modelData.title
                            selected: backend.discover.shelf === modelData.id
                            onClicked: backend.discover.category(modelData.id)
                        }
                    }
                }

                // Home: the user's own Lenses first, the kinds, and a handful to try.
                Flickable {
                    id: home
                    visible: window.atHome
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentHeight: homeColumn.height + 16
                    ScrollBar.vertical: ScrollBar {}
                    readonly property int columns: width >= 330 ? 3 : 2
                    readonly property real tileSide: Math.floor(width / columns)
                    Column {
                        id: homeColumn
                        width: home.width
                        spacing: 4

                        SectionTitle {
                            visible: window.favoriteLenses.length > 0
                            text: qsTr("Favorites")
                            action: window.favoriteLenses.length > home.columns * 2 ? qsTr("See all %1").arg(window.favoriteLenses.length) : ""
                            onActed: window.tab = "favorites"
                        }
                        Flow {
                            visible: window.favoriteLenses.length > 0
                            width: parent.width
                            Repeater {
                                model: window.favoriteLenses.slice(0, home.columns * 2)
                                LensTile { required property var modelData; lens: modelData; side: home.tileSide; activeFocusOnTab: true }
                            }
                        }

                        SectionTitle {
                            visible: window.recentLenses.length > 0
                            text: qsTr("Worn lately")
                        }
                        Flow {
                            visible: window.recentLenses.length > 0
                            width: parent.width
                            Repeater {
                                model: window.recentLenses.slice(0, home.columns)
                                LensTile { required property var modelData; lens: modelData; side: home.tileSide; activeFocusOnTab: true }
                            }
                        }

                        SectionTitle {
                            visible: backend.lenses.length > 0
                            text: qsTr("Browse by kind")
                        }
                        Flow {
                            visible: backend.lenses.length > 0
                            width: parent.width
                            bottomPadding: 6
                            Repeater {
                                model: window.kinds
                                Item {
                                    id: kindCard
                                    required property var modelData
                                    readonly property int count: window.kindCounts[modelData.key] || 0
                                    visible: count > 0
                                    width: home.tileSide
                                    height: Math.round(home.tileSide * 0.62)
                                    activeFocusOnTab: true
                                    Accessible.role: Accessible.Button
                                    Accessible.name: qsTr("%1, %2 Lenses").arg(modelData.label).arg(count)
                                    Keys.onReturnPressed: window.browse(modelData.key)
                                    Keys.onSpacePressed: window.browse(modelData.key)
                                    Item {
                                        anchors.fill: parent
                                        anchors.margins: 4
                                        Thumb {
                                            anchors.fill: parent
                                            source: window.kindFaces[kindCard.modelData.key] || ""
                                        }
                                        Rectangle {
                                            anchors.fill: parent
                                            radius: 12
                                            border.width: kindCard.activeFocus ? 3 : 1
                                            border.color: kindCard.activeFocus ? window.ink : kindHover.hovered ? Qt.alpha(window.ink, 0.5) : Qt.alpha(window.ink, 0.08)
                                            gradient: Gradient {
                                                GradientStop { position: 0; color: kindHover.hovered ? "#00000000" : "#1f000000" }
                                                GradientStop { position: 1; color: "#cc000000" }
                                            }
                                        }
                                        Column {
                                            anchors.left: parent.left
                                            anchors.bottom: parent.bottom
                                            anchors.margins: 9
                                            Label {
                                                text: kindCard.modelData.label
                                                font.pixelSize: 15
                                                font.weight: Font.Bold
                                                font.variableAxes: { "wdth": 88 }
                                                color: "white"
                                            }
                                            Label {
                                                text: String(kindCard.count)
                                                font.pixelSize: 11
                                                color: "#b3ffffff"
                                            }
                                        }
                                        HoverHandler { id: kindHover }
                                        TapHandler { onTapped: window.browse(kindCard.modelData.key) }
                                    }
                                }
                            }
                        }

                        SectionTitle {
                            visible: window.picks.length > 0
                            text: qsTr("Try one")
                            action: qsTr("Shuffle")
                            onActed: window.shuffle()
                        }
                        Flow {
                            visible: window.picks.length > 0
                            width: parent.width
                            Repeater {
                                model: window.picks
                                LensTile { required property var modelData; lens: modelData; side: home.tileSide; activeFocusOnTab: true }
                            }
                        }

                        Label {
                            visible: backend.lenses.length === 0
                            width: parent.width
                            topPadding: 60
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: window.quiet
                            text: qsTr("No Lenses here yet. Find one in Discover, or import one from the ⋮ menu on the picture.")
                        }
                        Label {
                            visible: backend.lenses.length > 0 && window.favoriteLenses.length === 0
                            width: parent.width
                            topPadding: 8
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: window.quiet
                            font.pixelSize: 12
                            text: qsTr("Star a Lens to keep it at the top of this page.")
                        }
                    }
                }

                // SnapKam's own effects: they go over the picture, with or without a Lens.
                // The effects in use keep their place at the top with their controls; only
                // the list to pick from scrolls, so nothing has to be scrolled back to.
                ColumnLayout {
                    id: effectsPage
                    visible: window.atEffects
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0
                    readonly property string wanted: effectFilter.text.trim().toLowerCase()
                    readonly property bool narrow: width < 340
                    function shown(custom) {
                        return backend.effects.filter(effect => !!effect.custom === custom
                                                      && (wanted.length === 0 || effect.name.toLowerCase().indexOf(wanted) >= 0))
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        spacing: 8
                        Label {
                            id: inUseTitle
                            Layout.leftMargin: 4
                            text: qsTr("In use")
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                            font.variableAxes: { "wdth": 88 }
                            color: window.ink
                        }
                        Label {
                            Layout.alignment: Qt.AlignBaseline
                            text: qsTr("%1 of %2").arg(backend.effectLayers.length).arg(backend.mostEffects)
                            font.pixelSize: 11
                            color: window.quiet
                        }
                        Item { Layout.fillWidth: true }
                        AbstractButton {
                            id: allOff
                            visible: backend.effectLayers.length > 1
                            Layout.rightMargin: 4
                            hoverEnabled: true
                            onClicked: backend.clearEffects()
                            contentItem: Label {
                                text: qsTr("Turn all off")
                                font.pixelSize: 12
                                font.underline: allOff.visualFocus
                                color: allOff.hovered || allOff.visualFocus ? Material.accent : window.quiet
                            }
                        }
                    }
                    Label {
                        visible: backend.effectLayers.length === 0
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        leftPadding: 4
                        rightPadding: 4
                        wrapMode: Text.Wrap
                        color: window.quiet
                        font.pixelSize: 12
                        text: qsTr("Nothing on. Pick up to %1 below; each can go on the person, the background or everything.").arg(backend.mostEffects)
                    }
                    // In the order they are drawn: each works on what the one before it left.
                    // In a short window the strips scroll by themselves and leave room for the list.
                    Flickable {
                        id: inUse
                        visible: backend.effectLayers.length > 0
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        Layout.preferredHeight: Math.min(strips.height, Math.max(120, effectsPage.height * 0.55))
                        clip: true
                        contentHeight: strips.height
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: inUse.contentHeight > inUse.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
                        Column {
                            id: strips
                            width: inUse.width
                            spacing: 6
                            Repeater {
                                model: backend.effectLayers
                                Rectangle {
                                    id: layerCard
                                    required property var modelData
                                    required property int index
                                    width: strips.width
                                    height: layerBody.implicitHeight + 16
                                    radius: 12
                                    color: window.raised
                                    ColumnLayout {
                                        id: layerBody
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 8
                                        anchors.leftMargin: 12
                                        spacing: 4
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 6
                                            Label {
                                                text: qsTr("%1.").arg(layerCard.index + 1)
                                                font.pixelSize: 12
                                                font.weight: Font.DemiBold
                                                color: Material.accent
                                            }
                                            Label {
                                                Layout.fillWidth: true
                                                text: layerCard.modelData.name
                                                font.pixelSize: 14
                                                font.weight: Font.DemiBold
                                                font.variableAxes: { "wdth": 88 }
                                                color: window.ink
                                                elide: Text.ElideRight
                                            }
                                            AbstractButton {
                                                id: offButton
                                                implicitWidth: 22
                                                implicitHeight: 22
                                                hoverEnabled: true
                                                onClicked: backend.toggleEffect(layerCard.modelData.id)
                                                Accessible.name: qsTr("Turn off %1").arg(layerCard.modelData.name)
                                                ToolTip.visible: hovered
                                                ToolTip.delay: 400
                                                ToolTip.text: qsTr("Turn off")
                                                background: Rectangle {
                                                    radius: 11
                                                    color: offButton.hovered ? window.panel : "transparent"
                                                    border.width: offButton.visualFocus ? 2 : 0
                                                    border.color: Material.accent
                                                }
                                                contentItem: Label {
                                                    text: "✕"
                                                    font.pixelSize: 12
                                                    horizontalAlignment: Text.AlignHCenter
                                                    verticalAlignment: Text.AlignVCenter
                                                    color: offButton.hovered || offButton.visualFocus ? Material.accent : window.quiet
                                                }
                                            }
                                        }
                                        // Where it goes and how strong, side by side; one under
                                        // the other when the pane is narrow.
                                        GridLayout {
                                            Layout.fillWidth: true
                                            columns: effectsPage.narrow ? 1 : 2
                                            columnSpacing: 12
                                            rowSpacing: 2
                                            Rectangle {
                                                implicitWidth: whereRow.implicitWidth + 2
                                                implicitHeight: 26
                                                radius: 13
                                                color: "transparent"
                                                border.width: 1
                                                border.color: window.line
                                                Row {
                                                    id: whereRow
                                                    x: 1
                                                    y: 1
                                                    Repeater {
                                                        model: window.wheres
                                                        AbstractButton {
                                                            id: whereButton
                                                            required property string modelData
                                                            required property int index
                                                            readonly property bool selected: layerCard.modelData.where === index
                                                            height: 24
                                                            implicitWidth: whereName.implicitWidth + 20
                                                            hoverEnabled: true
                                                            onClicked: backend.setEffectWhere(layerCard.modelData.id, index)
                                                            Accessible.name: qsTr("%1 on %2").arg(layerCard.modelData.name).arg(modelData)
                                                            background: Rectangle {
                                                                radius: 12
                                                                color: whereButton.selected ? Qt.alpha(Material.accent, 0.2) : whereButton.hovered ? window.panel : "transparent"
                                                                border.width: whereButton.selected || whereButton.visualFocus ? 1 : 0
                                                                border.color: Material.accent
                                                            }
                                                            contentItem: Label {
                                                                id: whereName
                                                                text: whereButton.modelData
                                                                font.pixelSize: 11
                                                                font.weight: whereButton.selected ? Font.DemiBold : Font.Normal
                                                                horizontalAlignment: Text.AlignHCenter
                                                                verticalAlignment: Text.AlignVCenter
                                                                color: window.ink
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                            Slider {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 26
                                                from: 0
                                                to: 1
                                                value: layerCard.modelData.amount
                                                // The stack is told when the slider is let go: telling it while
                                                // it moves would rebuild this strip under the pointer.
                                                onPressedChanged: if (!pressed) backend.setEffectAmount(layerCard.modelData.id, value)
                                                Accessible.name: qsTr("Strength of %1").arg(layerCard.modelData.name)
                                                ToolTip.visible: hovered && !pressed
                                                ToolTip.delay: 600
                                                ToolTip.text: qsTr("Strength")
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        Layout.preferredHeight: 1
                        color: window.line
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        Layout.bottomMargin: 8
                        spacing: 8
                        Rectangle {
                            Layout.preferredWidth: Math.min(220, effectsPage.width - 60)
                            Layout.preferredHeight: 32
                            radius: 16
                            color: window.raised
                            border.width: effectFilter.activeFocus ? 2 : 0
                            border.color: Material.accent
                            Label {
                                id: filterGlass
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: "⌕"
                                font.pixelSize: 15
                                color: window.quiet
                            }
                            TextInput {
                                id: effectFilter
                                anchors.left: filterGlass.right
                                anchors.leftMargin: 6
                                anchors.right: parent.right
                                anchors.rightMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                color: window.ink
                                selectionColor: Material.accent
                                selectedTextColor: window.onAccent
                                font.family: window.font.family
                                font.pixelSize: 12
                                clip: true
                                selectByMouse: true
                                Accessible.name: filterHint.text
                                Keys.onEscapePressed: { text = ""; focus = false }
                                // Enter turns on the only effect left by the filter.
                                Keys.onReturnPressed: {
                                    const left = effectsPage.shown(false).concat(effectsPage.shown(true))
                                    if (effectsPage.wanted.length > 0 && left.length === 1)
                                        backend.toggleEffect(left[0].id)
                                }
                                Label {
                                    id: filterHint
                                    visible: effectFilter.text.length === 0
                                    text: qsTr("Filter effects")
                                    font.pixelSize: 12
                                    color: window.quiet
                                }
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            Layout.rightMargin: 4
                            text: effectsPage.wanted.length > 0
                                  ? qsTr("%1 of %2").arg(effectsPage.shown(false).length + effectsPage.shown(true).length).arg(backend.effects.length)
                                  : String(backend.effects.length)
                            font.pixelSize: 11
                            color: window.quiet
                        }
                    }

                    Flickable {
                        id: effectList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentHeight: effectsColumn.height + 16
                        ScrollBar.vertical: ScrollBar {}
                        Column {
                            id: effectsColumn
                            width: effectList.width
                            spacing: 6
                            readonly property int across: width < 300 ? 1 : 2
                            readonly property real tile: (width - (across - 1) * 8) / across

                            Grid {
                                width: parent.width
                                columns: effectsColumn.across
                                spacing: 8
                                Repeater {
                                    model: effectsPage.shown(false)
                                    EffectRow { required property var modelData; effect: modelData; width: effectsColumn.tile }
                                }
                            }
                            Label {
                                visible: effectsPage.wanted.length > 0 && effectsPage.shown(false).length + effectsPage.shown(true).length === 0
                                width: parent.width
                                leftPadding: 4
                                topPadding: 6
                                color: window.quiet
                                font.pixelSize: 12
                                text: qsTr("No effect has “%1” in its name.").arg(effectFilter.text.trim())
                            }

                            SectionTitle {
                                text: qsTr("Yours")
                                action: qsTr("Open my effects folder")
                                onActed: backend.openEffectsFolder()
                            }
                            Grid {
                                width: parent.width
                                columns: effectsColumn.across
                                spacing: 8
                                Repeater {
                                    model: effectsPage.shown(true)
                                    EffectRow { required property var modelData; effect: modelData; width: effectsColumn.tile }
                                }
                            }
                            Label {
                                width: parent.width
                                leftPadding: 4
                                rightPadding: 4
                                wrapMode: Text.Wrap
                                color: window.quiet
                                font.pixelSize: 12
                                lineHeight: 1.25
                                text: backend.effects.some(effect => effect.custom)
                                      ? qsTr("Save a file in your effects folder and the picture changes at once. Click the picture to give an effect a new roll of the dice.")
                                      : qsTr("An effect is a short text file. Open your effects folder to get a first one to change, with a guide beside it; saving the file changes the picture at once.")
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: window.discovering
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 4
                    Label {
                        Layout.fillWidth: true
                        visible: backend.discover.status.length > 0
                        leftPadding: 4
                        text: backend.discover.status
                        font.pixelSize: 12
                        color: window.quiet
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: backend.importStatus.length > 0
                        leftPadding: 4
                        wrapMode: Text.Wrap
                        text: backend.importStatus
                        font.pixelSize: 12
                        color: window.quiet
                    }
                    GridView {
                        id: discoverGrid
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        cellWidth: Math.floor(width / (width >= 330 ? 3 : 2))
                        cellHeight: cellWidth + 34
                        model: backend.discover.results
                        cacheBuffer: 600
                        activeFocusOnTab: true
                        keyNavigationEnabled: true
                        highlight: null
                        onActiveFocusChanged: if (activeFocus && currentIndex < 0 && count > 0) currentIndex = 0
                        Keys.onReturnPressed: if (currentIndex >= 0) {
                            window.previewLens = backend.discover.results[currentIndex]
                            lensPreview.open()
                        }
                        Keys.onEscapePressed: search.forceActiveFocus()
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Item {
                            required property var modelData
                            width: discoverGrid.cellWidth
                            height: discoverGrid.cellHeight
                            Accessible.role: Accessible.Button
                            Accessible.name: modelData.name
                            Item {
                                id: discoverTile
                                x: 4
                                y: 4
                                width: parent.width - 8
                                height: width
                                // The archive's own picture, with the Lens's icon behind it
                                // when that picture is missing.
                                Image {
                                    anchors.fill: parent
                                    source: modelData.icon.length > 0 ? modelData.icon : modelData.poster
                                    asynchronous: true
                                    sourceSize.width: 360
                                    fillMode: Image.PreserveAspectCrop
                                    cache: true
                                }
                                Image {
                                    anchors.fill: parent
                                    source: modelData.poster
                                    asynchronous: true
                                    sourceSize.width: 360
                                    fillMode: Image.PreserveAspectCrop
                                    cache: true
                                    visible: status === Image.Ready
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    radius: 12
                                    color: "transparent"
                                    border.width: discoverHover.hovered || (discoverGrid.activeFocus && GridView.isCurrentItem) ? 2 : 1
                                    border.color: discoverHover.hovered ? Qt.alpha(window.ink, 0.5) : Qt.alpha(window.ink, 0.08)
                                }
                                Rectangle {
                                    visible: modelData.video !== ""
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    anchors.margins: 6
                                    width: 24
                                    height: 24
                                    radius: 12
                                    color: "#a6101114"
                                    Label { anchors.centerIn: parent; text: "▶"; font.pixelSize: 11; color: "white" }
                                }
                                HoverHandler { id: discoverHover }
                                TapHandler { onTapped: { window.previewLens = modelData; lensPreview.open() } }
                            }
                            Label {
                                x: 6
                                y: discoverTile.y + discoverTile.height + 2
                                width: parent.width - 12
                                text: modelData.name
                                elide: Text.ElideRight
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                color: window.ink
                            }
                            Label {
                                x: 6
                                y: discoverTile.y + discoverTile.height + 16
                                width: parent.width - 12
                                text: modelData.creator
                                elide: Text.ElideRight
                                font.pixelSize: 11
                                color: window.quiet
                            }
                        }
                        Label {
                            anchors.centerIn: parent
                            visible: discoverGrid.count === 0
                            width: parent.width - 40
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: window.quiet
                            text: backend.discover.busy ? qsTr("Looking…") : qsTr("Search Jaku's Lens archive for a Lens, or pick a shelf.")
                        }
                    }
                }

                ColumnLayout {
                    visible: !window.atHome && !window.atEffects && !window.discovering
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 4
                    Label {
                        visible: window.searching
                        leftPadding: 4
                        text: window.shownLenses.length === 1 ? qsTr("1 Lens found. Enter puts it on.")
                              : window.shownLenses.length > 0 ? qsTr("%1 found. Enter puts the first one on.").arg(window.shownLenses.length) : ""
                        font.pixelSize: 12
                        color: window.quiet
                    }
                    GridView {
                        id: grid
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        cellWidth: Math.floor(width / (width >= 330 ? 3 : 2))
                        cellHeight: cellWidth + 30
                        model: window.shownLenses
                        cacheBuffer: 600
                        activeFocusOnTab: true
                        keyNavigationEnabled: true
                        highlightFollowsCurrentItem: true
                        highlight: null
                        onActiveFocusChanged: if (activeFocus && currentIndex < 0 && count > 0) currentIndex = 0
                        Keys.onReturnPressed: if (currentIndex >= 0) window.wear(window.shownLenses[currentIndex])
                        Keys.onSpacePressed: if (currentIndex >= 0) window.wear(window.shownLenses[currentIndex])
                        Keys.onEscapePressed: search.forceActiveFocus()
                        ScrollBar.vertical: ScrollBar {}
                        delegate: LensTile {
                            required property var modelData
                            lens: modelData
                            side: grid.cellWidth
                            marked: grid.activeFocus && GridView.isCurrentItem
                        }
                        Label {
                            anchors.centerIn: parent
                            visible: grid.count === 0
                            width: parent.width - 40
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: window.quiet
                            text: window.searching ? qsTr("No Lens is called “%1”, and no creator is either.").arg(search.text.trim())
                                  : window.tab === "favorites" ? qsTr("No favorites yet. Star a Lens to keep it here.")
                                  : qsTr("No Lenses of this kind.")
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: lensPreview
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(460, window.width - 48)
        padding: 0
        property var lens: window.previewLens
        background: Rectangle { color: window.panel; radius: 16; border.width: 1; border.color: window.line }
        contentItem: ColumnLayout {
            spacing: 0
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(width * 9 / 16)
                Image {
                    anchors.fill: parent
                    source: lensPreview.lens ? (lensPreview.lens.icon.length > 0 ? lensPreview.lens.icon : lensPreview.lens.poster) : ""
                    asynchronous: true
                    fillMode: Image.PreserveAspectCrop
                }
                Image {
                    anchors.fill: parent
                    source: lensPreview.lens ? lensPreview.lens.poster : ""
                    asynchronous: true
                    fillMode: Image.PreserveAspectCrop
                    visible: status === Image.Ready
                }
            }
            ColumnLayout {
                Layout.margins: 14
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: lensPreview.lens ? lensPreview.lens.name : ""
                    elide: Text.ElideRight
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                    color: window.ink
                }
                Label {
                    Layout.fillWidth: true
                    text: lensPreview.lens ? lensPreview.lens.creator : ""
                    elide: Text.ElideRight
                    color: window.quiet
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("From Snapchat's Lens archive, through Jaku.")
                    font.pixelSize: 11
                    color: window.quiet
                }
                RowLayout {
                    spacing: 8
                    Chip {
                        text: qsTr("Import")
                        selected: true
                        implicitHeight: 34
                        enabled: !backend.importing && lensPreview.lens !== null
                        onClicked: {
                            backend.importJakuLens(lensPreview.lens)
                            lensPreview.close()
                        }
                    }
                    Chip {
                        text: qsTr("Close")
                        implicitHeight: 34
                        onClicked: lensPreview.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: removeLensDialog
        anchors.centerIn: parent
        title: qsTr("Remove Lens")
        modal: true
        standardButtons: Dialog.NoButton
        property var lens: window.removingLens
        ColumnLayout {
            spacing: 10
            Label {
                width: 360
                wrapMode: Text.Wrap
                text: qsTr("Remove “%1” from your library? Its archive and picture are deleted. You can find it again in Discover.").arg(removeLensDialog.lens ? removeLensDialog.lens.name : "")
            }
            RowLayout {
                spacing: 8
                Chip {
                    text: qsTr("Remove")
                    selected: true
                    implicitHeight: 34
                    onClicked: {
                        if (removeLensDialog.lens)
                            backend.removeLens(removeLensDialog.lens.id)
                        removeLensDialog.close()
                    }
                }
                Chip {
                    text: qsTr("Cancel")
                    implicitHeight: 34
                    onClicked: removeLensDialog.close()
                }
            }
        }
    }

    FileDialog {
        id: photoDialog
        title: qsTr("Choose a photo for this Lens")
        nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.webp *.bmp)")]
        onAccepted: backend.chooseLensPhoto(selectedFile)
    }

    FileDialog {
        id: lensDialog
        objectName: "lensDialog"
        title: qsTr("Import Snapchat Lens archive")
        nameFilters: [qsTr("Snapchat Lens archives (*.zip *.asset)"), qsTr("All files (*)")]
        onAccepted: backend.importLens(selectedFile)
    }

    Dialog {
        id: linkDialog
        anchors.centerIn: parent
        title: qsTr("Import from Snapchat")
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onOpened: lensLink.forceActiveFocus()
        onAccepted: backend.importLens(lensLink.text.trim())

        TextField {
            id: lensLink
            width: 380
            placeholderText: qsTr("Snapchat Lens share link")
            Accessible.name: placeholderText
            onAccepted: linkDialog.accept()
        }
    }

    Dialog {
        id: deviceDialog
        anchors.centerIn: parent
        title: qsTr("Virtual camera device")
        modal: true
        standardButtons: Dialog.Close
        ColumnLayout {
            spacing: 10
            Label {
                text: backend.outputDevices.length > 0
                      ? qsTr("Other apps see this device as a camera. It has to be one that no other program is writing to.")
                      : qsTr("No virtual camera device was found on this computer.")
                wrapMode: Text.Wrap
                Layout.preferredWidth: 440
                opacity: 0.85
            }
            ComboBox {
                visible: backend.outputDevices.length > 0
                Layout.fillWidth: true
                model: backend.outputDeviceNames
                currentIndex: Math.max(0, backend.outputDevices.indexOf(backend.outputDevice))
                onActivated: backend.outputDevice = backend.outputDevices[currentIndex]
                Accessible.name: qsTr("Loopback output device")
            }
            Label {
                text: qsTr("To make a device just for SnapKam, run this in a terminal, then open this dialog again:")
                wrapMode: Text.Wrap
                Layout.preferredWidth: 440
                opacity: 0.85
            }
            TextArea {
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: true
                font.family: "monospace"
                text: backend.createDeviceCommand()
            }
        }
    }

    Shortcut { sequences: [StandardKey.Quit]; onActivated: Qt.quit() }
    Shortcut {
        sequences: [StandardKey.Find]
        onActivated: { window.browserShown = true; search.forceActiveFocus() }
    }
    Shortcut { sequence: "Ctrl+R"; onActivated: window.surprise() }
    Shortcut { sequence: "Ctrl+B"; onActivated: window.browserShown = !window.browserShown }
    Connections {
        target: backend
        function onPhotoRequested() { photoDialog.open() }
    }
    Connections {
        target: backend
        function onLensesChanged() {
            if (window.picks.length === 0) window.shuffle()
            if (backend.lenses.length === 0 && window.tab !== "discover" && startTab === "")
                window.tab = "discover"
        }
    }
    Connections {
        target: backend.discover
        function onResultsChanged() {
            if (window.pendingDiscoverAction.length === 0 || backend.discover.results.length === 0)
                return
            const lens = backend.discover.results[0]
            const action = window.pendingDiscoverAction
            window.pendingDiscoverAction = ""
            if (action === "preview") {
                window.previewLens = lens
                lensPreview.open()
            } else if (action === "import") {
                backend.importJakuLens(lens)
            }
        }
    }
    Component.onCompleted: {
        backend.attach(preview.videoSink)
        window.sourceIndex = !startWithPattern && backend.sources.length > 1 ? 1 : 0
        backend.selectSource(window.sourceIndex)
        backend.restoreLastLens()
        shuffle()
        if (startTab !== "")
            window.tab = startTab
        else if (backend.lenses.length === 0)
            window.tab = "discover"
        if (discoverQuery !== "") {
            window.tab = "discover"
            search.text = discoverQuery
            backend.discover.search(discoverQuery)
        }
        if (window.tab === "discover" && !window.discoverStarted) {
            window.discoverStarted = true
            backend.discover.loadCategories()
            backend.discover.top()
        }
    }
}
