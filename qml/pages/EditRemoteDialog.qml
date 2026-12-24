import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

Dialog {
    id: dialog

    // set when editing; null for a new connection
    property var remote: null
    readonly property bool isNew: !remote

    readonly property var types: ["sftp", "smb", "webdav", "ftp", "onedrive", "drive", "dropbox"]
    readonly property var typeNames: [qsTr("SFTP (SSH)"), qsTr("SMB (Windows, Samba, NAS)"), qsTr("WebDAV / Nextcloud"),
                                      qsTr("FTP / FTPS"), "OneDrive", "Google Drive", "Dropbox"]
    property string type: remote ? remote.type : "sftp"
    readonly property bool isCloud: type === "onedrive" || type === "drive" || type === "dropbox"

    // rclone option name, label, kind: text | number | password | url
    function fieldsFor(t) {
        if (t === "sftp") return [
            { key: "host", label: qsTr("Server"), kind: "text", required: true, hint: qsTr("nas.local oder 192.168.178.20") },
            { key: "port", label: qsTr("Port"), kind: "number", hint: "22" },
            { key: "user", label: qsTr("Benutzer"), kind: "text" },
            { key: "pass", label: qsTr("Passwort"), kind: "password" },
            { key: "key_file", label: qsTr("Schlüsseldatei (statt Passwort)"), kind: "text", hint: "/home/defaultuser/.ssh/id_ed25519" }
        ]
        if (t === "smb") return [
            { key: "host", label: qsTr("Server"), kind: "text", required: true, hint: qsTr("fritz.box oder 192.168.178.1") },
            { key: "port", label: qsTr("Port"), kind: "number", hint: "445" },
            { key: "user", label: qsTr("Benutzer"), kind: "text" },
            { key: "pass", label: qsTr("Passwort"), kind: "password" },
            { key: "domain", label: qsTr("Domäne"), kind: "text", hint: "WORKGROUP" }
        ]
        if (t === "webdav") return [
            { key: "url", label: qsTr("Adresse"), kind: "url", required: true, hint: "https://cloud.example.org/remote.php/dav/files/NAME" },
            { key: "user", label: qsTr("Benutzer"), kind: "text" },
            { key: "pass", label: qsTr("Passwort / App-Passwort"), kind: "password" }
        ]
        if (t === "ftp") return [
            { key: "host", label: qsTr("Server"), kind: "text", required: true, hint: "fritz.box" },
            { key: "port", label: qsTr("Port"), kind: "number", hint: "21" },
            { key: "user", label: qsTr("Benutzer"), kind: "text" },
            { key: "pass", label: qsTr("Passwort"), kind: "password" }
        ]
        return []
    }
    property var fields: fieldsFor(type)

    property string token: ""
    property string authState: ""   // "", "waiting", "ok", "failed"
    property string authMessage: ""

    // Enter goes on to the next text field; after the last one it closes the keyboard
    function focusField(index) {
        var next = index < fieldRepeater.count ? fieldRepeater.itemAt(index) : null
        if (next && next.field)
            next.field.forceActiveFocus()
        else
            subPathField.forceActiveFocus()
    }

    function param(key) {
        return remote && remote.params && remote.params[key] !== undefined ? String(remote.params[key]) : ""
    }

    // rclone wants host and port apart ("host:port" as host fails with "too
    // many colons in address"), but addresses are often pasted whole, e.g.
    // ftp://name@abc.myfritz.net:12345/folder
    function splitAddress(text) {
        var r = { host: text.trim(), port: "", user: "", path: "" }
        r.host = r.host.replace(/^[a-z][a-z0-9+.-]*:\/\//i, "")
        var slash = r.host.indexOf("/")
        if (slash >= 0) {
            r.path = r.host.substring(slash).replace(/^\/+|\/+$/g, "")
            r.host = r.host.substring(0, slash)
        }
        var at = r.host.lastIndexOf("@")
        if (at >= 0) {
            r.user = r.host.substring(0, at).split(":")[0]
            r.host = r.host.substring(at + 1)
        }
        // one colon only, or an IPv6 address in brackets
        var m = /^([^:]+|\[[^\]]+\]):(\d*)$/.exec(r.host)
        if (m) {
            r.host = m[1]
            r.port = m[2]
        }
        return r
    }

    Connections {
        target: Rclone
        onAuthUrl: {
            dialog.authMessage = qsTr("Im Browser anmelden und rclone erlauben. Danach hierher zurückkehren.")
            Qt.openUrlExternally(url)
        }
        onAuthToken: {
            dialog.token = token
            dialog.authState = "ok"
            dialog.authMessage = qsTr("Anmeldung erfolgreich.")
        }
        onAuthFailed: {
            dialog.authState = "failed"
            dialog.authMessage = message
        }
    }

    onRejected: Rclone.cancelAuthorize()

    canAccept: {
        if (!Rclone.isValidName(nameField.text.trim())) return false
        for (var i = 0; i < fieldRepeater.count; i++) {
            var it = fieldRepeater.itemAt(i)
            if (it && it.required && it.value.trim() === "") return false
            if (it && it.key === "host" && splitAddress(it.value).host === "") return false
        }
        if (isCloud && isNew && token === "") return false
        return true
    }

    onAccepted: {
        var params = {}
        for (var i = 0; i < fieldRepeater.count; i++) {
            var it = fieldRepeater.itemAt(i)
            params[it.key] = it.value.trim()
        }
        var subPath = subPathField.text.trim()
        if (params["host"] !== undefined) {
            var addr = splitAddress(params["host"])
            params["host"] = addr.host
            if (addr.port !== "") params["port"] = addr.port
            if (addr.user !== "" && params["user"] === "") params["user"] = addr.user
            if (addr.path !== "" && subPath === "") subPath = addr.path
        }
        if (type === "webdav")
            params["vendor"] = ["nextcloud", "owncloud", "sharepoint", "other"][vendorBox.currentIndex]
        if (type === "ftp") {
            params["explicit_tls"] = tlsBox.currentIndex === 1 ? "true" : "false"
            params["tls"] = tlsBox.currentIndex === 2 ? "true" : "false"
            params["no_check_certificate"] = certSwitch.checked ? "true" : "false"
            params["disable_tls13"] = tls12Switch.checked ? "true" : "false"
        }
        if (isCloud && token !== "")
            params["token"] = token
        if (type === "drive" && isNew)
            params["scope"] = "drive"
        Rclone.saveRemote(isNew, nameField.text.trim(), type, params, {
            "subPath": subPath,
            "cacheMode": ["writes", "full", "off"][cacheBox.currentIndex],
            "readOnly": readOnlySwitch.checked,
            "autoMount": autoMountSwitch.checked,
            "dirCacheTime": ["1m", "15m", "1h"][dirCacheBox.currentIndex]
        })
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width

            DialogHeader {
                title: dialog.isNew ? qsTr("Neue Verbindung") : dialog.remote.name
                acceptText: qsTr("Speichern")
            }

            ComboBox {
                visible: dialog.isNew
                label: qsTr("Art")
                currentIndex: dialog.types.indexOf(dialog.type)
                menu: ContextMenu {
                    Repeater {
                        model: dialog.typeNames
                        MenuItem { text: modelData }
                    }
                }
                onCurrentIndexChanged: if (currentIndex >= 0) dialog.type = dialog.types[currentIndex]
            }

            TextField {
                id: nameField
                width: parent.width
                readOnly: !dialog.isNew
                text: dialog.remote ? dialog.remote.name : ""
                label: dialog.isNew ? qsTr("Name (wird zum Ordnernamen)") : qsTr("Name")
                placeholderText: qsTr("Name, z. B. NAS")
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                description: text !== "" && !Rclone.isValidName(text.trim())
                             ? qsTr("Nur Buchstaben, Ziffern, _ . - (keine Leerzeichen)")
                             : Rclone.mountPointFor(text.trim() || "…").replace(/^\/home\/[^/]+/, "~")
                EnterKey.iconSource: "image://theme/icon-m-enter-next"
                EnterKey.onClicked: dialog.focusField(0)
            }

            // ---- server fields
            Repeater {
                id: fieldRepeater
                model: dialog.fields
                delegate: Item {
                    property string key: modelData.key
                    property int fieldIndex: index
                    property Item field: loader.item
                    property bool required: !!modelData.required
                    property string value: loader.item ? loader.item.text : ""
                    width: column.width
                    height: loader.height
                    Loader {
                        id: loader
                        width: parent.width
                        sourceComponent: modelData.kind === "password" ? pwComp : textComp
                    }
                    Component {
                        id: textComp
                        TextField {
                            width: parent ? parent.width : 0
                            label: modelData.label + (modelData.required ? "" : qsTr(" (optional)"))
                            placeholderText: modelData.hint || modelData.label
                            text: dialog.param(modelData.key)
                            inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                              | (modelData.kind === "number" ? Qt.ImhDigitsOnly : 0)
                                              | (modelData.kind === "url" ? Qt.ImhUrlCharactersOnly : 0)
                            EnterKey.iconSource: "image://theme/icon-m-enter-next"
                            EnterKey.onClicked: dialog.focusField(fieldIndex + 1)
                        }
                    }
                    Component {
                        id: pwComp
                        PasswordField {
                            width: parent ? parent.width : 0
                            label: modelData.label
                            placeholderText: dialog.remote && dialog.remote.hasPassword
                                             ? qsTr("unverändert lassen") : modelData.label
                            EnterKey.iconSource: "image://theme/icon-m-enter-next"
                            EnterKey.onClicked: dialog.focusField(fieldIndex + 1)
                        }
                    }
                }
            }

            ComboBox {
                id: vendorBox
                visible: dialog.type === "webdav"
                label: qsTr("Server-Art")
                currentIndex: Math.max(0, ["nextcloud", "owncloud", "sharepoint", "other"].indexOf(dialog.param("vendor") || "nextcloud"))
                menu: ContextMenu {
                    MenuItem { text: "Nextcloud" }
                    MenuItem { text: "ownCloud" }
                    MenuItem { text: qsTr("SharePoint") }
                    MenuItem { text: qsTr("Anderer") }
                }
            }

            ComboBox {
                id: tlsBox
                visible: dialog.type === "ftp"
                label: qsTr("Verschlüsselung")
                currentIndex: dialog.param("tls") === "true" ? 2 : dialog.param("explicit_tls") === "true" || dialog.isNew ? 1 : 0
                menu: ContextMenu {
                    MenuItem { text: qsTr("Keine (unsicher)") }
                    MenuItem { text: qsTr("Explizites TLS (FTPES)") }
                    MenuItem { text: qsTr("Implizites TLS (FTPS, Port 990)") }
                }
            }
            TextSwitch {
                id: certSwitch
                visible: dialog.type === "ftp" && tlsBox.currentIndex > 0
                text: qsTr("Zertifikat nicht prüfen")
                description: qsTr("Für Router und NAS mit selbst ausgestelltem Zertifikat")
                checked: dialog.param("no_check_certificate") === "true"
            }
            TextSwitch {
                id: tls12Switch
                visible: dialog.type === "ftp" && tlsBox.currentIndex > 0
                text: qsTr("Höchstens TLS 1.2")
                description: qsTr("Mit TLS 1.3 bleiben Uploads zur Fritz!Box hängen")
                checked: dialog.param("disable_tls13") !== "false"
            }

            // ---- cloud login
            Column {
                visible: dialog.isCloud
                width: parent.width
                spacing: Theme.paddingMedium

                Label {
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2*x
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.highlightColor
                    text: !dialog.isNew && dialog.remote.hasToken && dialog.token === ""
                          ? qsTr("Angemeldet. Neu anmelden nur, wenn die Verbindung nicht mehr geht.")
                          : qsTr("Die Anmeldung läuft im Browser. rclone wartet auf dem Telefon auf die Rückmeldung.")
                }
                Button {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: Rclone.authorizing ? qsTr("Abbrechen") : qsTr("Im Browser anmelden")
                    onClicked: {
                        if (Rclone.authorizing) {
                            Rclone.cancelAuthorize()
                            dialog.authState = ""
                            dialog.authMessage = ""
                        } else {
                            dialog.authState = "waiting"
                            dialog.authMessage = qsTr("Starte Anmeldung …")
                            Rclone.startAuthorize(dialog.type)
                        }
                    }
                }
                Label {
                    visible: dialog.authMessage !== ""
                    x: Theme.horizontalPageMargin
                    width: parent.width - 2*x
                    wrapMode: Text.WordWrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: dialog.authState === "failed" ? Theme.errorColor : Theme.highlightColor
                    text: dialog.authMessage
                }
                TextArea {
                    width: parent.width
                    label: qsTr("Oder Token einfügen")
                    placeholderText: qsTr("Token von „rclone authorize %1“ am PC").arg(dialog.type)
                    font.pixelSize: Theme.fontSizeExtraSmall
                    text: dialog.token
                    onTextChanged: if (text.trim() !== dialog.token) dialog.token = text.trim()
                }
            }

            SectionHeader { text: qsTr("Einbinden") }

            TextField {
                id: subPathField
                width: parent.width
                label: qsTr("Unterordner auf dem Server (optional)")
                placeholderText: dialog.type === "smb" ? qsTr("Freigabe/Ordner, leer = alle Freigaben") : qsTr("leer = Hauptordner")
                text: dialog.remote ? dialog.remote.subPath : ""
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.iconSource: "image://theme/icon-m-enter-close"
                EnterKey.onClicked: focus = false
            }

            ComboBox {
                id: cacheBox
                label: qsTr("Zwischenspeicher")
                currentIndex: Math.max(0, ["writes", "full", "off"].indexOf(dialog.remote ? dialog.remote.cacheMode : "writes"))
                description: [
                    qsTr("Geschriebene Dateien landen erst auf dem Telefon und werden sofort danach hochgeladen. Alle Apps können schreiben."),
                    qsTr("Auch gelesene Dateien werden zwischengespeichert: gut für Videos und Musik, braucht Platz."),
                    qsTr("Alles geht direkt zum Server. Manche Apps können dann nicht speichern.")
                ][currentIndex]
                menu: ContextMenu {
                    MenuItem { text: qsTr("Beim Schreiben (empfohlen)") }
                    MenuItem { text: qsTr("Vollständig") }
                    MenuItem { text: qsTr("Aus") }
                }
            }

            ComboBox {
                id: dirCacheBox
                label: qsTr("Ordnerlisten merken")
                currentIndex: Math.max(0, ["1m", "15m", "1h"].indexOf(dialog.remote ? dialog.remote.dirCacheTime : "1m"))
                description: currentIndex === 0
                             ? qsTr("Änderungen auf dem Server erscheinen nach spätestens einer Minute.")
                             : qsTr("Schon geöffnete Ordner erscheinen sofort, auch wenn eine Festplatte am Router schläft. Änderungen, die andere auf dem Server machen, erscheinen erst nach dieser Zeit.")
                menu: ContextMenu {
                    MenuItem { text: qsTr("1 Minute") }
                    MenuItem { text: qsTr("15 Minuten") }
                    MenuItem { text: qsTr("1 Stunde") }
                }
            }

            TextSwitch {
                id: autoMountSwitch
                text: qsTr("Beim Start einbinden")
                description: qsTr("Nach dem ersten Entsperren des Telefons, sobald das Netz da ist")
                checked: dialog.remote ? dialog.remote.autoMount : false
            }

            TextSwitch {
                id: readOnlySwitch
                text: qsTr("Nur lesen")
                description: qsTr("Schützt die Dateien auf dem Server vor Änderungen und Löschen")
                checked: dialog.remote ? dialog.remote.readOnly : false
            }
        }

        VerticalScrollDecorator { }
    }
}
