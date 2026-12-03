// KWin script: tell bigscreen-focus.py which process owns the focused window.
function report(window) {
    callDBus("org.local.BigscreenFocus", "/Focus", "org.local.BigscreenFocus",
             "Activated", String(window ? window.pid : 0));
}
workspace.windowActivated.connect(report);
report(workspace.activeWindow);
