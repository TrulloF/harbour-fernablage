import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

// shown when "Trennen" finds programs that use the folder
Page {
    id: page
    property string name
    property var programs: []
    property string names
    property bool canEnd
    property bool force

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            PageHeader { title: qsTr("„%1“ trennen?").arg(page.name) }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.Wrap
                color: Theme.highlightColor
                text: qsTr("Der Ordner wird noch benutzt von: %1").arg(page.names)
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: page.canEnd
                      ? qsTr("Beim Beenden gehen Eingaben verloren, die dort noch nicht gespeichert sind, und laufende Kopien brechen ab. Was nach 3 Sekunden noch läuft, wird zwangsweise beendet.")
                      : qsTr("Darunter ist ein Systemdienst, den Fernablage nicht beendet. Bitte später noch einmal versuchen.")
            }

            Button {
                visible: page.canEnd
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: qsTr("Beenden und trennen")
                onClicked: {
                    Rclone.endProgramsAndUnmount(page.name, page.programs, page.force)
                    pageStack.pop()
                }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: qsTr("Eingebunden lassen")
                onClicked: pageStack.pop()
            }
        }

        VerticalScrollDecorator { }
    }
}
