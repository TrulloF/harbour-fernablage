import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

Page {
    id: page

    function askUnmount(name) {
        Rclone.unmount(name, false)
    }

    // The list is updated in place: replacing the whole model on every status
    // change recreated the delegates and closed open context menus.
    ListModel { id: remoteModel }

    function syncModel() {
        var list = Rclone.remotes
        var i, j
        for (i = remoteModel.count - 1; i >= 0; i--) {
            var found = false
            for (j = 0; j < list.length; j++)
                if (list[j].name === remoteModel.get(i).name) { found = true; break }
            if (!found) remoteModel.remove(i)
        }
        for (i = 0; i < list.length; i++) {
            var js = JSON.stringify(list[i])
            if (i < remoteModel.count && remoteModel.get(i).name === list[i].name) {
                if (remoteModel.get(i).json !== js) remoteModel.setProperty(i, "json", js)
            } else {
                remoteModel.insert(i, { "name": list[i].name, "json": js })
            }
        }
    }

    Component.onCompleted: syncModel()

    Connections {
        target: Rclone
        onRemotesChanged: page.syncModel()
        onUnmountBlocked: pageStack.push(Qt.resolvedUrl("UnmountPage.qml"),
                                         { name: name, pending: pending, failed: failed })
        onUnmountInUse: {
            pageStack.completeAnimation() // the page before may still be closing
            pageStack.push(Qt.resolvedUrl("InUsePage.qml"),
                           { name: name, programs: programs, names: names, canEnd: canEnd, force: force })
        }
    }

    SilicaListView {
        id: list
        anchors.fill: parent
        model: remoteModel

        PullDownMenu {
            MenuItem {
                text: qsTr("Einstellungen")
                onClicked: pageStack.push(Qt.resolvedUrl("SettingsPage.qml"))
            }
            MenuItem {
                text: qsTr("Neue Verbindung")
                enabled: Rclone.daemonRunning && Rclone.configState === "encrypted"
                onClicked: pageStack.push(Qt.resolvedUrl("EditRemoteDialog.qml"))
            }
            MenuItem {
                text: qsTr("Aktualisieren")
                visible: Rclone.daemonRunning
                onClicked: Rclone.refresh()
            }
        }

        header: Column {
            width: list.width
            spacing: Theme.paddingMedium

            PageHeader { title: "Fernablage" }

            // ---- rclone missing
            Label {
                visible: !Rclone.installed
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                color: Theme.highlightColor
                text: qsTr("Fernablage bindet Netz- und Cloudspeicher (SFTP, SMB, WebDAV/Nextcloud, FTP, OneDrive, Google Drive, Dropbox) als Ordner ein, die jede App benutzen kann – auch der Dateimanager. Dafür braucht sie rclone (rclone.org, etwa 25 MB Download).")
            }
            Button {
                visible: !Rclone.installed && !Installer.running
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("rclone herunterladen")
                onClicked: Installer.install()
            }
            ProgressBar {
                visible: Installer.running
                width: parent.width
                minimumValue: 0
                maximumValue: 1
                value: Installer.progress
                label: Installer.status
            }
            Label {
                visible: !Rclone.installed && !Installer.running && Installer.status !== ""
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                color: Theme.errorColor
                text: Installer.status
            }

            // ---- service state
            Row {
                visible: Rclone.installed && !Rclone.daemonRunning
                x: Theme.horizontalPageMargin
                spacing: Theme.paddingMedium
                BusyIndicator {
                    size: BusyIndicatorSize.Small
                    running: Rclone.starting
                    visible: running
                    anchors.verticalCenter: parent.verticalCenter
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.highlightColor
                    text: Rclone.starting ? qsTr("Starte rclone-Dienst …") : qsTr("rclone-Dienst läuft nicht")
                }
            }
            Button {
                visible: Rclone.installed && !Rclone.daemonRunning && !Rclone.starting
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Dienst starten")
                onClicked: Rclone.startDaemon()
            }

            // ---- credentials
            Label {
                visible: Rclone.configState === "pending"
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.highlightColor
                text: qsTr("Die Zugangsdaten werden verschlüsselt, sobald keine Verbindung mehr eingebunden ist.")
            }
            Label {
                visible: Rclone.configState === "locked"
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.errorColor
                text: qsTr("Die gespeicherten Zugangsdaten lassen sich nicht entschlüsseln. Wenn das so bleibt (z. B. nach Zurücksetzen von Sailfish Secrets), alle Verbindungen neu anlegen. Die alte Datei wird dabei nicht gelöscht, nur beiseitegelegt.")
            }
            Button {
                visible: Rclone.configState === "locked"
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Neu anfangen")
                onClicked: Remorse.popupAction(page, qsTr("Verbindungen werden zurückgesetzt"),
                                               function() { Rclone.resetCredentials() })
            }

            // ---- last error
            BackgroundItem {
                visible: Rclone.lastError !== ""
                width: parent.width
                height: errLabel.height + 2*Theme.paddingSmall
                onClicked: Rclone.clearError()
                Label {
                    id: errLabel
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2*x
                    anchors.verticalCenter: parent.verticalCenter
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.errorColor
                    text: qsTr("%1  (antippen zum Schließen)").arg(Rclone.lastError)
                }
            }
        }

        delegate: ListItem {
            id: item
            property var r: JSON.parse(model.json)
            contentHeight: Math.max(Theme.itemSizeLarge, col.height + 2*Theme.paddingMedium)

            menu: Component {
                ContextMenu {
                    MenuItem {
                        text: item.r.mounted ? qsTr("Trennen") : qsTr("Einbinden")
                        enabled: !item.r.busy
                        onClicked: item.r.mounted ? page.askUnmount(item.r.name) : Rclone.mount(item.r.name)
                    }
                    MenuItem {
                        visible: item.r.mounted
                        text: qsTr("Ordner öffnen")
                        onClicked: Rclone.openFolder(item.r.name)
                    }
                    MenuItem {
                        visible: item.r.mounted
                        enabled: !item.r.busy && item.r.warmText === ""
                        text: qsTr("Ordner neu einlesen")
                        onClicked: Rclone.rereadFolders(item.r.name)
                    }
                    MenuItem {
                        text: qsTr("Bearbeiten")
                        onClicked: pageStack.push(Qt.resolvedUrl("EditRemoteDialog.qml"), { remote: item.r })
                    }
                    MenuItem {
                        text: qsTr("Löschen")
                        enabled: !item.r.mounted && item.r.cachePending === 0
                        onClicked: pageStack.push(Qt.resolvedUrl("DeleteDialog.qml"), { name: item.r.name })
                    }
                }
            }

            onClicked: pageStack.push(Qt.resolvedUrl("RemotePage.qml"), { name: r.name })

            Column {
                id: col
                anchors {
                    left: parent.left; leftMargin: Theme.horizontalPageMargin
                    right: openButton.visible ? openButton.left : sw.left; rightMargin: Theme.paddingMedium
                    verticalCenter: parent.verticalCenter
                }
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    color: item.highlighted ? Theme.highlightColor : Theme.primaryColor
                    text: item.r.name
                }
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.secondaryColor
                    text: item.r.typeLabel + (item.r.server ? " · " + item.r.server : "")
                }
                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: item.r.cachePending > 0 ? Theme.errorColor
                         : item.r.mounted ? Theme.highlightColor : Theme.secondaryColor
                    text: app.statusText(item.r)
                }
                Label {
                    visible: item.r.erroredFiles > 0
                    width: parent.width
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.errorColor
                    text: qsTr("%1 Uploads fehlgeschlagen – rclone versucht es weiter").arg(item.r.erroredFiles)
                }
                Label {
                    visible: item.r.error !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.errorColor
                    text: item.r.error
                }
            }

            IconButton {
                id: openButton
                anchors.right: sw.left
                anchors.verticalCenter: parent.verticalCenter
                visible: item.r.mounted
                icon.source: "image://theme/icon-m-folder"
                onClicked: Rclone.openFolder(item.r.name)
            }

            Switch {
                id: sw
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                automaticCheck: false
                checked: item.r.mounted
                busy: item.r.busy || item.r.waitingUnmount
                enabled: Rclone.daemonRunning
                onClicked: {
                    if (item.r.busy) return
                    if (item.r.waitingUnmount) Rclone.cancelUnmountWhenDone(item.r.name)
                    else if (item.r.mounted) page.askUnmount(item.r.name)
                    else Rclone.mount(item.r.name)
                }
            }
        }

        ViewPlaceholder {
            enabled: list.count === 0 && Rclone.daemonRunning
            text: qsTr("Keine Verbindungen")
            hintText: qsTr("Von oben ziehen, um eine Verbindung anzulegen")
        }

        VerticalScrollDecorator { }
    }
}
