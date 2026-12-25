#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
root=$(realpath "$1")
repo=$(cd "$(dirname "$0")/.." && pwd)
packages=$(cat "$repo/kernel/uml/rootfs/plasma/cli-packages")
# New images contain a compositor and ordinary apps, no KDE desktop shell.
chroot "$root" /usr/bin/env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    $packages python3 weston xwayland foot mousepad thunar sudo fonts-dejavu-core fonts-noto-cjk \
    adwaita-icon-theme librsvg2-common xdg-terminal-exec libgl1-mesa-dri dbus-user-session dbus-x11
install -d "$root/etc/xdg"
printf 'foot.desktop\n' > "$root/etc/xdg/xdg-terminals.list"
# SSH is only started by the explicit application switch, never at guest boot.
mkdir -p "$root/etc/systemd/system"
ln -sf /dev/null "$root/etc/systemd/system/ssh.service"
ln -sf /dev/null "$root/etc/systemd/system/ssh.socket"
rm -f "$root"/etc/ssh/ssh_host_*_key "$root"/etc/ssh/ssh_host_*_key.pub
bash "$repo/scripts/build-mobile-weston.sh" "$root"
chroot "$root" useradd -m -s /bin/bash debian
chroot "$root" passwd -d debian
for group in sudo video audio input render; do
    if chroot "$root" getent group "$group" >/dev/null; then chroot "$root" usermod -a -G "$group" debian; fi
done
install -d "$root/etc/sudoers.d" "$root/etc/systemd/system/getty@tty1.service.d" "$root/home/debian/.config" "$root/etc/profile.d"
printf 'debian ALL=(ALL:ALL) NOPASSWD: ALL\n' > "$root/etc/sudoers.d/debian"
chmod 440 "$root/etc/sudoers.d/debian"
cat > "$root/etc/systemd/system/getty@tty1.service.d/autologin.conf" <<'UNIT'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin debian --noclear %I $TERM
UNIT
printf '# HarmoSail mobile desktop\n' > "$root/home/debian/.profile"
install -Dm755 "$repo/kernel/uml/rootfs/mobile/start-desktop" "$root/usr/local/lib/harmosail/start-desktop"
install -Dm755 "$repo/kernel/uml/rootfs/mobile/start-app" "$root/usr/local/lib/harmosail/start-app"
install -Dm755 "$repo/kernel/uml/rootfs/mobile/install-mobile" "$root/usr/local/lib/harmosail/install-mobile"
install -Dm644 "$repo/kernel/uml/rootfs/mobile/weston.ini" "$root/usr/local/share/harmosail/weston.ini"
install -Dm644 "$repo/kernel/uml/rootfs/plasma/starter-login.sh" "$root/usr/local/share/harmosail/starter-login.sh"
printf '. /usr/local/share/harmosail/starter-login.sh\n' > "$root/etc/profile.d/harmosail-starter-session.sh"
chroot "$root" chown -R debian:debian /home/debian
! chroot "$root" dpkg-query -W plasma-desktop >/dev/null 2>&1
