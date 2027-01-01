TARGET = harbour-fernablage

CONFIG += sailfishapp c++11

# The version lives only in the spec (Version:). qmake runs in the build
# engine, so it can read the spec from the source tree (shown on the About page).
APP_VERSION = $$system("grep -m1 '^Version:' $$_PRO_FILE_PWD_/rpm/harbour-fernablage.spec | tr -s ' ' | cut -d' ' -f2 | tr -cd '[:alnum:].'")
isEmpty(APP_VERSION): error("Could not read Version: from rpm/harbour-fernablage.spec")
DEFINES += APP_VERSION=\\\"$$APP_VERSION\\\"
# gui-private for QZipReader (unpacks the rclone download)
QT += quick network gui-private dbus

QMAKE_LFLAGS += -rdynamic

# Sailfish Secrets: plain LIBS (PKGCONFIG would disturb sailfishapp)
LIBS += -lsailfishsecrets
INCLUDEPATH += /usr/include/Sailfish

SOURCES += src/harbour-fernablage.cpp \
    src/rcclient.cpp \
    src/rclonemanager.cpp \
    src/rcloneinstaller.cpp \
    src/secretstore.cpp

HEADERS += src/rcclient.h \
    src/rclonemanager.h \
    src/rcloneinstaller.h \
    src/paths.h \
    src/secretstore.h \
    src/translation.h

DISTFILES += qml/harbour-fernablage.qml \
    qml/cover/CoverPage.qml \
    qml/pages/*.qml \
    rpm/harbour-fernablage.spec \
    harbour-fernablage.desktop \
    systemd/harbour-fernablage-rclone.service \
    systemd/harbour-fernablage-automount.service \
    sailjail/player.profile \
    translations/*.ts

# The texts in the code are German; -de stays untranslated, -en is the
# translation for every other language (src/translation.h).
TRANSLATIONS += translations/harbour-fernablage-de.ts \
    translations/harbour-fernablage-en.ts

SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172
