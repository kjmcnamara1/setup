import QtQuick
import Quickshell.Hyprland
import Quickshell.Io
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import qs.Modules.Plugins

PluginComponent {
    id: root

    // "" = default submap
    property string submap: ""

    onSubmapChanged: setVisibilityOverride(CompositorService.isHyprland && submap !== "")
    Component.onCompleted: setVisibilityOverride(false)

    Connections {
        target: Hyprland
        function onRawEvent(event) {
            if (event.name === "submap")
                root.submap = event.data;
        }
    }

    // Seed state in case a submap is already active when DMS (re)starts.
    Process {
        running: CompositorService.isHyprland
        command: ["hyprctl", "submap"]
        stdout: StdioCollector {
            onStreamFinished: {
                const s = text.trim();
                root.submap = s === "default" ? "" : s;
            }
        }
    }

    horizontalBarPill: Component {
        Row {
            spacing: Theme.spacingXS
            DIcon {
                name: "keyboard"
                size: root.iconSize
                color: Theme.primary
                anchors.verticalCenter: parent.verticalCenter
            }
            StyledText {
                text: root.submap.toUpperCase()
                font.pixelSize: root.textSize
                font.weight: Font.Bold
                color: Theme.primary
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    verticalBarPill: Component {
        DIcon {
            name: "keyboard"
            size: root.iconSize
            color: Theme.primary
        }
    }
}
