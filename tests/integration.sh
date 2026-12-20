#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the project root. The test builds an isolated copy with dummy paths.
set -eu
umask 022
d=$(mktemp -d /tmp/ksmoke.XXXXXX)
echo "Fixture: $d"
export HOME="$d" XDG_RUNTIME_DIR="$d"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$d/no-system-bus" DBUS_SESSION_BUS_ADDRESS="unix:path=$d/no-session-bus"
cp -r CMakeLists.txt config.h.cmake cmake po src ui tests "$d/"
cd "$d"
mkdir locale
grub-editenv env create
mkdir scripts
touch scripts/memtest
mkdir -p grub.d themes/poly
echo 'desktop-image: "background.png"' >themes/poly/theme.txt
cp "$OLDPWD/logo.png" themes/poly/background.png
printf 'GRUB_THEME="%s/themes/poly/theme.txt"\n' "$d" >grub.d/67theme.cfg
echo 'GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"' >grub.d/77plymouth.cfg
echo 'GRUB_CMDLINE_LINUX_DEFAULT="$GRUB_CMDLINE_LINUX_DEFAULT a=b"' >grub.d/local.cfg
echo "# protected" >grub.d/eac.cfg
echo "GRUB_DEFAULT='Advanced options>entry'
GRUB_TIMEOUT_STYLE=hidden
GRUB_TIMEOUT=0
GRUB_DISABLE_SUBMENU=false" > grub
cat >menu <<'TEST'
set default="${next_entry}"
set next_entry=
save_env next_entry
menuentry 'First' $menuentry_id_option 'first' {
 linux /vmlinuz
}
submenu "Advanced options"{
menuentry "B1ackOS GNU/Linux, with Linux 7.3.9+deb14-amd64" --class b1ack $menuentry_id_option 'entry' {
 linux /vmlinuz
 }
}
TEST
cp menu base
cat >scripts/10_linux <<'TEST'
#!/bin/sh
cat base
TEST
cat >scripts/35_uefi <<'TEST'
#!/bin/sh
cat <<'MENU'
if [ "$grub_platform" = efi ]; then
 menuentry 'UEFI' --id 'fw' {
  fwsetup
 }
fi
MENU
TEST
chmod +x scripts/10_linux scripts/35_uefi
cat >mkconfig <<'TEST'
#!/bin/sh
sysconfdir="$PWD"
if test -f ${sysconfdir}/default/grub ; then
  . ${sysconfdir}/default/grub
fi
for x in ${sysconfdir}/default/grub.d/*.cfg ; do
  if [ -e "$x" ]; then . "$x"; fi
done
if [ "$GRUB_RECORDFAIL_TIMEOUT" = 7 ]; then
    test ! -e grub.d/90-local.cfg && test -e grub.d/local.cfg && grep -q 'quiet splash' grub.d/77plymouth.cfg || exit 42
    echo checked > draft-checked
fi
[ "$1" = -o ] || exit 2
if [ -s grub.kcm-menu.json ]; then
    exec "$PWD/build/bin/10_menu" > "$2"
fi
case "$(cat mode)" in
    fail) exit 3 ;;
    crash) kill -KILL "$$" ;;
    noclear) sed '/^save_env next_entry/d' menu > "$2" ;;
    wrongtheme) cat menu > "$2"; echo 'set theme=($root)/themes/other/theme.txt' >> "$2" ;;
    theme) cat menu > "$2"; echo 'set theme=($root)/themes/poly/theme.txt' >> "$2" ;;
    broken) echo 'menuentry "oops" {' > "$2" ;;
    empty) echo 'set timeout=0' > "$2" ;;
    lost) echo 'menuentry test { true; }' > "$2" ;;
    *) cat menu > "$2"
       echo 'set timeout_style=menu' >> "$2"
       echo 'set timeout=5' >> "$2" ;;
esac
TEST
cat >probe <<'TEST'
#!/bin/sh
case "$1:$(cat mode)" in
    --target=abstraction:lvm|--target=abstraction:diskfilter|--target=abstraction:cryptodisk) cat mode ;;
    --target=abstraction:*) ;;
    --target=fs:btrfs|--target=fs:zfs) cat mode ;;
    --target=fs:probeerror) exit 1 ;;
    --target=fs:*) echo ext2 ;;
    *) exit 1 ;;
esac
TEST
chmod +x mkconfig probe
sed -i '/KAUTH_HELPER_MAIN/d' src/helper/helper.cpp
cat >>CMakeLists.txt <<'TEST'
add_executable(smoke tests/integration.cpp src/helper/helper.cpp src/helper/systems.cpp src/common.cpp src/menu.cpp src/assets.cpp)
target_include_directories(smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/src/helper)
target_compile_definitions(smoke PRIVATE TRANSLATION_DOMAIN="kcm-grub2")
target_link_libraries(smoke PRIVATE KF6::KCMUtils KF6::AuthCore KF6::I18n Qt6::Widgets)
TEST
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DGRUB_CONFIG="$d/grub" -DGRUB_MENU="$d/menu" -DGRUB_ENV="$d/env" -DGRUB_MEMTEST="$d/scripts/memtest" -DGRUB_LOCALE="$d/locale" -DGRUB_INSTALL_EXE=/bin/false -DGRUB_MKCONFIG_EXE="$d/mkconfig" -DGRUB_PROBE_EXE="$d/probe" -DGRUB_SET_DEFAULT_EXE=/bin/false -DCMAKE_DISABLE_FIND_PACKAGE_HD=ON -DCMAKE_DISABLE_FIND_PACKAGE_ImageMagick=ON
cmake --build build --target smoke kcm_grub2 kcm_grub2_generator -j4
QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME="$d/config" build/bin/smoke "$d/build/bin/kcm_grub2.so"
if [ "${KCM_TEST_BOOT:-0}" = 1 ]; then
    mkdir scripts/proxifiedScripts
    cat >scripts/proxifiedScripts/linux <<'TEST'
#!/bin/sh
echo "menuentry 'Unfiltered' --id unfiltered { linux /vmlinuz; }"
TEST
    printf "#!/bin/sh\n#THIS IS A GRUB PROXY SCRIPT\n'%s/scripts/proxifiedScripts/linux' | %s/scripts/bin/grubcfg_proxy test\n" "$PWD" "$PWD" >scripts/21_linux_proxy
    cp scripts/21_linux_proxy scripts/22_linux_proxy
    chmod +x scripts/proxifiedScripts/linux scripts/21_linux_proxy scripts/22_linux_proxy
    echo '{"version":1,"items":[],"scripts":[{"name":"21_linux_proxy","original":true}]}' >grub.kcm-menu.json
    build/bin/10_menu >proxy.cfg
    test "$(grep -c Unfiltered proxy.cfg)" = 1
    printf '#!/bin/sh\n#THIS IS A GRUB PROXY SCRIPT\n"%s/scripts/proxifiedScripts/linux"|"%s/scripts/bin/grubcfg_proxy" test\n' "$PWD" "$PWD" >scripts/22_linux_proxy
    printf '#!/bin/sh\necho "menuentry other { true; }"\n' >scripts/proxifiedScripts/other
    printf '#!/bin/sh\n#THIS IS A GRUB PROXY SCRIPT\n# second source\necho "menuentry filtered { true; }"\nexit 0\n"%s/scripts/proxifiedScripts/other" | "%s/scripts/bin/grubcfg_proxy" test\n' "$PWD" "$PWD" >scripts/23_other_proxy
    chmod +x scripts/23_other_proxy scripts/proxifiedScripts/other
    echo '{"version":1,"items":[],"scripts":[{"name":"22_linux_proxy","unfiltered":true}]}' >grub.kcm-menu.json
    build/bin/10_menu >proxy.cfg
    test "$(grep -c Unfiltered proxy.cfg)" = 1
    grep -q filtered proxy.cfg
    chmod -x scripts/23_other_proxy
    echo "Proxy OK"
    mv grub.kcm-menu.json proxy.json
    chmod -x scripts/21_linux_proxy scripts/22_linux_proxy
    sh tests/uefi.sh
    sh tests/bios.sh
fi
