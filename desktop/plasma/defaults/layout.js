// Initial layout only. Subsequent sessions use the user's saved Plasma configuration.
var spaces = desktops();
for (var n = 0; n < spaces.length; ++n) {
    var d = spaces[n];
    d.wallpaperPlugin = "org.kde.image";
    d.currentConfigGroup = ["Wallpaper", "org.kde.image", "General"];
    d.writeConfig("Image", "file:///run/pocket/plasma/solstice.png");
}
var previous = panels();
var bar = new Panel();
bar.location = "top";
bar.height = 32;
bar.floating = false;
bar.addWidget("org.kde.plasma.kickoff");
bar.addWidget("org.kde.plasma.appmenu");
bar.addWidget("org.kde.plasma.panelspacer");
bar.addWidget("org.kde.plasma.systemtray");
var clock = bar.addWidget("org.kde.plasma.digitalclock");
clock.currentConfigGroup = ["Appearance"];
clock.writeConfig("showDate", false);

var dock = new Panel();
dock.location = "bottom";
dock.height = 54;
dock.alignment = "center";
dock.lengthMode = "fit";
dock.floating = true;
var apps = dock.addWidget("org.kde.plasma.icontasks");
apps.currentConfigGroup = ["General"];
apps.writeConfig("launchers", [
    "applications:org.kde.dolphin.desktop", "applications:firefox-esr.desktop",
    "applications:org.kde.konsole.desktop", "applications:org.kde.kate.desktop",
    "applications:libreoffice-writer.desktop", "applications:org.kde.gwenview.desktop",
    "applications:org.kde.discover.desktop", "applications:systemsettings.desktop"
]);
if (apps && clock) {
    for (var i = 0; i < previous.length; ++i) previous[i].remove();
    print("LAYOUT_OK");
}
