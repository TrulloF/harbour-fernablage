import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0
import "pages"

ApplicationWindow {
    id: app

    // poll the upload state only while the app is in front (uploads that are
    // still running keep the polling on, see RcloneManager::updatePolling)
    Binding {
        target: Rclone
        property: "active"
        value: Qt.application.state === Qt.ApplicationActive
    }

    function formatBytes(b) {
        if (b < 0) return "?"
        var units = ["B", "KB", "MB", "GB", "TB"]
        var i = 0
        while (b >= 1024 && i < units.length - 1) { b /= 1024; i++ }
        return (i === 0 ? b : b.toFixed(1)).toString().replace(".", ",") + " " + units[i]
    }

    // short text for the second line of a connection
    function statusText(r) {
        if (r.busy) return r.busyText
        if (r.waitingUnmount) return qsTr("Trennt nach %1 Uploads …").arg(r.uploadsQueued + r.uploadsInProgress)
        if (r.mounted) {
            if (r.unresponsive) return qsTr("Server antwortet nicht – Apps in diesem Ordner können hängen")
            var up = r.uploadsQueued + r.uploadsInProgress
            if (up > 0) return up === 1 ? qsTr("Lädt hoch: 1 Datei") : qsTr("Lädt hoch: %1 Dateien").arg(up)
            if (r.warmText) return qsTr("Eingebunden · %1").arg(r.warmText)
            return qsTr("Eingebunden: %1").arg(r.mountPoint.replace(/^\/home\/[^/]+/, "~"))
        }
        if (r.cachePending > 0) return r.cachePending === 1 ? qsTr("1 Datei wartet auf Upload – einbinden") : qsTr("%1 Dateien warten auf Upload – einbinden").arg(r.cachePending)
        return qsTr("Nicht eingebunden")
    }

    initialPage: Component { MainPage { } }
    cover: Qt.resolvedUrl("cover/CoverPage.qml")
    allowedOrientations: defaultAllowedOrientations
    _defaultPageOrientations: Orientation.All // pages are portrait only otherwise
}
