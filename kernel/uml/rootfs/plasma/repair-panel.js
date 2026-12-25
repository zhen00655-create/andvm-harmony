// SPDX-License-Identifier: GPL-2.0-only
// Plasma runs desktop update scripts once per user, after loading the layout.
var existing = panels();
if (existing.length === 1 && existing[0].location === "bottom" &&
    existing[0].widgets().length === 0) {
    var panel = existing[0];
    panel.addWidget("org.kde.plasma.kickoff");
    var tasks = panel.addWidget("org.kde.plasma.icontasks");
    tasks.currentConfigGroup = ["General"];
    tasks.writeConfig("launchers", ["applications:org.kde.konsole.desktop"]);
    panel.addWidget("org.kde.plasma.digitalclock");
}
