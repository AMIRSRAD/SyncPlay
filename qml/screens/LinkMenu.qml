import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// A web link in the chat was clicked. Videos can be played right here; the rest goes to the browser.
PopMenu {
    id: root
    property string url
    parent: Overlay.overlay
    function follow(link) {
        const video = /\.(mp4|mkv|webm|avi|mov|m4v|m3u8|mpd|ts|mp3|flac|aac|ogg|opus|wav|m4a)(\?|#|$)/i.test(link)
            || /^https?:\/\/([a-z0-9-]+\.)*(youtube\.com\/(watch|live|shorts|playlist)|youtu\.be\/|vimeo\.com\/\d|twitch\.tv\/|dailymotion\.com\/video|streamable\.com\/|aparat\.com\/v)/i.test(link)
        if (!video) return App.openLink(link)
        url = link
        popup()
    }
    MenuRow { symbol: "play"; visible: !Session.active || Session.isHost; height: visible ? implicitHeight : 0
              text: Session.active ? qsTr("Play it for everyone") : qsTr("Play it here"); onTriggered: Control.open(root.url) }
    MenuRow { symbol: "globe"; text: qsTr("Open in the browser"); onTriggered: App.openLink(root.url) }
    MenuRow { symbol: "copy"; text: qsTr("Copy the link"); onTriggered: { App.copyText(root.url); App.toast(qsTr("Link copied"), "good") } }
}
