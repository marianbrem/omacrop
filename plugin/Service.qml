import Quickshell
import Quickshell.Io
import Quickshell.Wayland
import QtQuick
import qs.Commons as Commons

// Omarchy draws one background on every display. This draws a crop over it on
// the display it was made for. Omacrop installs this file and writes
// backgrounds.json, which names each display's crop and the Omarchy theme and
// background it was set over. A crop shows only over those, so choosing
// another background or theme in Omarchy works as it always does.
Item {
  id: root

  readonly property string stateHome: Quickshell.env("HOME") + "/.local/state"
  readonly property string current: stateHome + "/omarchy/current"
  property string theme: ""
  property string background: ""
  property bool probeAgain: false

  readonly property var crops: {
    try {
      var parsed = JSON.parse(file.text)
      return parsed && typeof parsed === "object" ? parsed : {}
    } catch (e) {
      return {}
    }
  }

  function cropFor(display) {
    var crop = crops[display]
    if (!crop || !background || crop.theme !== theme || crop.background !== background) return ""
    return String(crop.image || "")
  }

  function refresh() {
    if (probe.running) probeAgain = true
    else probe.running = true
  }

  Commons.WatchedFile {
    id: file
    path: root.stateHome + "/omacrop/backgrounds.json"
  }

  Process {
    id: probe
    running: true
    command: ["bash", "-c", 'printf "%s\\n" "$(cat "$1/theme.name")" "$(readlink -f "$1/background")"', "_", root.current]
    stdout: StdioCollector {
      onStreamFinished: {
        var lines = text.split("\n")
        root.theme = (lines[0] || "").trim()
        root.background = lines[1] || ""
      }
    }
    onExited: {
      if (!root.probeAgain) return
      root.probeAgain = false
      Qt.callLater(root.refresh)
    }
  }

  // The background is a link, so its folder is watched: watching the link
  // itself would follow it to the image.
  Process {
    running: true
    command: ["inotifywait", "-m", "-q", "-e", "create,moved_to,close_write", "--format", "%f", root.current]
    stdout: SplitParser {
      onRead: name => {
        if (name === "background" || name === "theme.name") root.refresh()
      }
    }
  }

  Variants {
    model: Quickshell.screens

    PanelWindow {
      id: panel
      required property var modelData
      readonly property string wanted: root.cropFor(modelData.name)
      // Outlives `wanted`, so the crop can fade out.
      property string shown: ""
      property bool loaded: false
      readonly property bool showing: wanted !== "" && loaded

      onWantedChanged: if (wanted) shown = wanted
      Component.onCompleted: if (wanted) shown = wanted

      screen: modelData
      visible: showing || picture.opacity > 0
      color: "transparent"
      anchors { top: true; bottom: true; left: true; right: true }
      exclusionMode: ExclusionMode.Ignore
      // Above Omarchy's background and below every window.
      WlrLayershell.namespace: "omacrop-background"
      WlrLayershell.layer: WlrLayer.Bottom
      WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
      // Clicks go through to Omarchy's background.
      mask: Region {}

      Image {
        id: picture
        anchors.fill: parent
        source: Commons.Util.fileUrl(panel.shown)
        // No more pixels than the display shows.
        sourceSize.width: Math.ceil(panel.modelData.width * panel.modelData.devicePixelRatio)
        sourceSize.height: Math.ceil(panel.modelData.height * panel.modelData.devicePixelRatio)
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        retainWhileLoading: true
        cache: false
        smooth: true
        mipmap: true
        onStatusChanged: {
          if (status === Image.Ready) panel.loaded = true
          else if (status !== Image.Loading) panel.loaded = false
        }

        opacity: panel.showing ? 1 : 0
        onOpacityChanged: if (opacity === 0 && !panel.wanted) panel.shown = ""
        Behavior on opacity {
          NumberAnimation { duration: Commons.Style.duration(280); easing.type: Easing.OutCubic }
        }
      }
    }
  }
}
