# The image server was stopped by one-tap.sh. Check that the signed update
# opens the installed desktop with the RC1 home directory and dock intact.
guest() { adb shell run-as "$id" "$@"; }
for i in {1..70}; do
    if guest ls files/rootfs/tmp/plasma-ready >/dev/null 2>&1; then break; fi
    sleep 1
done
guest ls files/rootfs/tmp/plasma-ready
guest grep "first.Wayland.frame.1170x540" files/pocketlinux.log
guest touch files/rootfs/root/upgrade-document
sleep 3
adb exec-out screencap -p > "$work/rc1.png"
adb shell am force-stop "$id"
guest mv files/rootfs/tmp/plasma-ready files/previous-ready
guest mv files/pocketlinux.log files/previous-session.log
adb install -r -g build/emulator-apk/PocketLinux.apk
test_frame_copy
adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity" --es gpu off
for i in {1..80}; do
    if guest ls files/rootfs/tmp/plasma-ready >/dev/null 2>&1; then break; fi
    sleep 1
done
guest ls files/rootfs/tmp/plasma-ready files/rootfs/root/upgrade-document
guest grep "first.Wayland.frame.2340x1080" files/pocketlinux.log
guest grep -q applications:firefox-esr.desktop files/rootfs/root/.config/plasma-org.kde.plasma.desktop-appletsrc
echo PLASMA_UPGRADE_OFFLINE_PASS
