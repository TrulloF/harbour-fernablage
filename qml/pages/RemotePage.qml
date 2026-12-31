import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

Page {
    id: page
    property string name

    function find(list) {
        for (var i = 0; i < list.length; i++)
            if (list[i].name === name) return list[i]
        return null
    }
    property var r: find(Rclone.remotes)

    property string testText
    property bool testOk
    property bool testing
    property string aboutText

    // deleted meanwhile
    onRChanged: if (!r && status === PageStatus.Active) pageStack.pop()
    onStatusChanged: if (!r && status === PageStatus.Active) pageStack.pop()

    Connections {
        target: Rclone
        onTestFinished: if (name === page.name) {
            page.testing = false
            page.testOk = ok
            page.testText = message
        }
        onAboutResult: if (name === page.name) {
            if (!ok) { page.aboutText = qsTr("nicht verfügbar"); return }
            var parts = []
            if (used >= 0) parts.push(qsTr("%1 belegt").arg(app.formatBytes(used)))
            if (free >= 0) parts.push(qsTr("%1 frei").arg(app.formatBytes(free)))
            if (total >= 0) parts.push(qsTr("von %1").arg(app.formatBytes(total)))
            page.aboutText = parts.length ? parts.join(", ") : qsTr("nicht verfügbar")
        }
    }

    Component.onCompleted: if (r && Rclone.daemonRunning) Rclone.queryAbout(name)

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            visible: !!page.r
            MenuItem {
                text: qsTr("Löschen")
                enabled: !!page.r && !page.r.mounted && page.r.cachePending === 0
                onClicked: pageStack.push(Qt.resolvedUrl("DeleteDialog.qml"), { name: page.name })
            }
            MenuItem {
                text: qsTr("Bearbeiten")
                onClicked: pageStack.push(Qt.resolvedUrl("EditRemoteDialog.qml"), { remote: page.r })
            }
            MenuItem {
                visible: !!page.r && page.r.mounted
                enabled: !!page.r && !page.r.busy && page.r.warmText === ""
                text: qsTr("Ordner neu einlesen")
                onClicked: Rclone.rereadFolders(page.name)
            }
        }

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium
            visible: !!page.r

            PageHeader {
                title: page.name
                description: page.r ? page.r.typeLabel : ""
            }

            TextSwitch {
                text: qsTr("Eingebunden")
                description: page.r ? app.statusText(page.r) : ""
                automaticCheck: false
                checked: !!page.r && page.r.mounted
                busy: !!page.r && (page.r.busy || page.r.waitingUnmount)
                enabled: Rclone.daemonRunning
                onClicked: {
                    if (!page.r || page.r.busy) return
                    if (page.r.waitingUnmount) Rclone.cancelUnmountWhenDone(page.name)
                    else if (page.r.mounted) Rclone.unmount(page.name, false)
                    else Rclone.mount(page.name)
                }
            }

            TextSwitch {
                text: qsTr("Beim Start einbinden")
                description: qsTr("Nach dem ersten Entsperren des Telefons, sobald das Netz da ist")
                automaticCheck: false
                checked: !!page.r && page.r.autoMount
                onClicked: if (page.r) Rclone.setAutoMount(page.name, !page.r.autoMount)
            }

            Label {
                visible: !!page.r && page.r.error !== ""
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.errorColor
                text: page.r ? page.r.error : ""
            }

            Button {
                visible: !!page.r && page.r.hostKeyChanged && !page.r.mounted
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                enabled: !!page.r && !page.r.busy
                text: qsTr("Neuen Serverschlüssel annehmen")
                onClicked: { page.testText = ""; Rclone.trustHostKey(page.name) }
            }

            Button {
                visible: !!page.r && page.r.mounted
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Ordner öffnen")
                onClicked: Rclone.openFolder(page.name)
            }

            SectionHeader { text: qsTr("Uploads") ; visible: !!page.r && page.r.mounted }
            DetailItem {
                visible: !!page.r && page.r.mounted
                label: qsTr("Laufen gerade")
                value: page.r ? page.r.uploadsInProgress : 0
            }
            DetailItem {
                visible: !!page.r && page.r.mounted
                label: qsTr("Warten")
                value: page.r ? page.r.uploadsQueued : 0
            }
            DetailItem {
                visible: !!page.r && page.r.mounted
                label: qsTr("Fehlgeschlagen")
                value: page.r ? page.r.erroredFiles : 0
            }
            Label {
                visible: !!page.r && page.r.mounted
                         && page.r.uploadsInProgress + page.r.uploadsQueued + page.r.erroredFiles > 0
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Bleibt ein Upload hängen: „Sofort trennen“, danach lässt er sich hier verwerfen.")
            }
            Label {
                visible: !!page.r && !page.r.mounted && page.r.cachePending > 0
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.errorColor
                text: page.r ? qsTr("Noch nicht auf dem Server, nur im Zwischenspeicher:\n")
                               + page.r.waitingFiles.slice(0, 10).join("\n")
                               + (page.r.cachePending > 10 ? "\n" + qsTr("… und %1 weitere").arg(page.r.cachePending - 10) : "")
                               + "\n" + qsTr("Einbinden, damit rclone sie hochlädt.") : ""
            }
            Button {
                visible: !!page.r && !page.r.mounted && page.r.cachePending > 0
                enabled: !!page.r && !page.r.busy && !page.r.ending
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Verwerfen …")
                onClicked: pageStack.push(Qt.resolvedUrl("DiscardDialog.qml"),
                                          { name: page.name, files: page.r.waitingFiles })
            }

            SectionHeader { text: qsTr("Verbindung") }
            DetailItem {
                visible: !!page.r && page.r.server !== ""
                label: page.r && page.r.type === "webdav" ? qsTr("Adresse") : qsTr("Server")
                value: page.r ? page.r.server : ""
            }
            DetailItem {
                visible: !!page.r && page.r.hostKey !== ""
                label: qsTr("Serverschlüssel")
                value: page.r ? page.r.hostKey : ""
            }
            DetailItem {
                visible: !!page.r && page.r.user !== ""
                label: qsTr("Benutzer")
                value: page.r ? page.r.user : ""
            }
            DetailItem {
                visible: !!page.r && page.r.subPath !== ""
                label: qsTr("Unterordner")
                value: page.r ? page.r.subPath : ""
            }
            DetailItem {
                label: qsTr("Ordner auf dem Telefon")
                value: page.r ? page.r.mountPoint.replace(/^\/home\/[^/]+/, "~") : ""
            }
            DetailItem {
                label: qsTr("Zwischenspeicher")
                value: !page.r ? "" : page.r.cacheMode === "off" ? "aus"
                     : page.r.cacheMode === "full" ? qsTr("vollständig") : qsTr("beim Schreiben")
            }
            DetailItem {
                label: qsTr("Ordnerlisten merken")
                value: !page.r ? "" : page.r.dirCacheTime === "1h" ? qsTr("1 Stunde")
                     : page.r.dirCacheTime === "15m" ? qsTr("15 Minuten") : qsTr("1 Minute")
            }
            DetailItem {
                visible: !!page.r && page.r.readOnly
                label: qsTr("Zugriff")
                value: qsTr("nur lesen")
            }
            DetailItem {
                label: qsTr("Speicherplatz")
                value: page.aboutText || "…"
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: page.testing ? qsTr("Teste …") : qsTr("Verbindung testen")
                enabled: !page.testing && Rclone.daemonRunning
                onClicked: {
                    page.testing = true
                    page.testText = ""
                    Rclone.testRemote(page.name)
                }
            }
            Label {
                visible: page.testText !== ""
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: page.testOk ? Theme.highlightColor : Theme.errorColor
                text: page.testText
            }
        }

        VerticalScrollDecorator { }
    }
}
