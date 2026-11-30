import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    visible: true
    width: 780
    height: 560
    minimumWidth: 560
    minimumHeight: 430
    title: qsTr("Snapcam Manager")
    Material.theme: Material.Dark
    Material.accent: backend.accent

    Shortcut {
        context: Qt.ApplicationShortcut
        sequences: [StandardKey.Quit]
        onActivated: Qt.quit()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: qsTr("Snap Camera")
                font.pixelSize: 23
            }
            Item { Layout.fillWidth: true }
            Label { text: backend.serverRunning ? qsTr("Local server running") : qsTr("Local server stopped") }
            Button {
                text: backend.serverRunning ? qsTr("Stop server") : qsTr("Start server")
                enabled: !backend.cameraRunning
                onClicked: backend.toggleServer()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            TextField {
                id: input
                Layout.fillWidth: true
                text: backend.defaultDevice
                placeholderText: qsTr("V4L2 device or test")
                Accessible.name: qsTr("Camera input device")
                enabled: !backend.cameraRunning
            }
            ComboBox {
                id: resolution
                model: ["720p", "1080p"]
                enabled: !backend.cameraRunning
                Accessible.name: qsTr("Render resolution")
            }
            Button {
                text: backend.cameraRunning ? qsTr("Stop Snap Camera") : qsTr("Start Snap Camera")
                highlighted: !backend.cameraRunning
                enabled: backend.cameraRunning || input.text.trim().length > 0
                onClicked: backend.toggleCamera(input.text.trim(), resolution.currentText, output.checked, gpuUi.checked)
            }
        }

        RowLayout {
            CheckBox {
                id: output
                text: qsTr("Virtual camera output")
                enabled: !backend.cameraRunning
            }
            CheckBox {
                id: gpuUi
                text: qsTr("GPU interface")
                checked: true
                enabled: !backend.cameraRunning
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: palette.mid }

        Label {
            text: qsTr("Local Lens catalog")
            font.pixelSize: 18
        }

        Label {
            visible: backend.cachedPackageCount > 0
            text: qsTr("%n browser package(s) awaiting Lens metadata", "", backend.cachedPackageCount)
        }

        RowLayout {
            Layout.fillWidth: true
            TextField {
                id: link
                Layout.fillWidth: true
                placeholderText: qsTr("Paste a Snapchat Lens share link")
                Accessible.name: placeholderText
                enabled: !backend.importing
                onAccepted: if (text.trim().length) backend.importLink(text)
            }
            Button {
                text: backend.importing ? qsTr("Importing…") : qsTr("Import Lens")
                highlighted: true
                enabled: !backend.importing && link.text.trim().length > 0
                onClicked: backend.importLink(link.text)
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: backend.lenses
            delegate: ItemDelegate {
                required property var modelData
                width: ListView.view.width
                text: modelData.user_display_name
                      ? qsTr("%1 · %2").arg(modelData.lens_name).arg(modelData.user_display_name)
                      : modelData.lens_name
            }
            ScrollBar.vertical: ScrollBar {}
            Label {
                anchors.centerIn: parent
                visible: list.count === 0
                text: qsTr("Import a Lens to get started")
            }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WrapAnywhere
            visible: text.length > 0
            text: backend.status
        }
    }
}
