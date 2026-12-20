#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the project root. The test builds an isolated copy with dummy paths.
set -eu
d=$(mktemp -d /tmp/ksmoke.XXXXXX)
echo "Fixture: $d"
cp -r CMakeLists.txt config.h.cmake cmake po src ui tests "$d/"
cd "$d"
mkdir locale
grub-editenv env create
touch memtest
mkdir -p grub.d themes/poly
echo 'desktop-image: "background.png"' >themes/poly/theme.txt
cp "$OLDPWD/logo.png" themes/poly/background.png
printf 'GRUB_THEME="%s/themes/poly/theme.txt"\n' "$d" >grub.d/67theme.cfg
echo 'GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"' >grub.d/77plymouth.cfg
echo 'GRUB_CMDLINE_LINUX_DEFAULT="$GRUB_CMDLINE_LINUX_DEFAULT a=b"' >grub.d/eac.cfg
echo "GRUB_DEFAULT='sub>entry'
GRUB_TIMEOUT_STYLE=hidden
GRUB_TIMEOUT=0
GRUB_DISABLE_SUBMENU=false" > grub
cat >menu <<'TEST'
set default="${next_entry}"
menuentry 'First' $menuentry_id_option 'first' {
 linux /vmlinuz
}
submenu 'Options' $menuentry_id_option 'sub' {
 menuentry 'Linux' $menuentry_id_option 'entry' {
 linux /vmlinuz
 }
}
TEST
cat >mkconfig <<'TEST'
#!/bin/sh
[ "$1" = -o ] || exit 2
case "$(cat mode)" in
    fail) exit 3 ;;
    broken) echo 'menuentry "oops" {' > "$2" ;;
    empty) echo 'set timeout=0' > "$2" ;;
    lost) echo 'menuentry test { true; }' > "$2" ;;
    *) cat menu > "$2"
       echo 'set timeout_style=menu' >> "$2"
       echo 'set timeout=5' >> "$2" ;;
esac
TEST
chmod +x mkconfig
sed -i '/KAUTH_HELPER_MAIN/d' src/helper/helper.cpp
cat >>CMakeLists.txt <<'TEST'
add_executable(smoke tests/integration.cpp src/helper/helper.cpp src/common.cpp)
target_include_directories(smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/src/helper)
target_compile_definitions(smoke PRIVATE TRANSLATION_DOMAIN="kcm-grub2")
target_link_libraries(smoke PRIVATE KF6::KCMUtils KF6::AuthCore KF6::I18n Qt6::Widgets)
TEST
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DGRUB_CONFIG="$d/grub" -DGRUB_MENU="$d/menu" -DGRUB_ENV="$d/env" -DGRUB_MEMTEST="$d/memtest" -DGRUB_LOCALE="$d/locale" -DGRUB_INSTALL_EXE=/bin/false -DGRUB_MKCONFIG_EXE="$d/mkconfig" -DGRUB_PROBE_EXE=/bin/true -DGRUB_SET_DEFAULT_EXE=/bin/false -DCMAKE_DISABLE_FIND_PACKAGE_HD=ON -DCMAKE_DISABLE_FIND_PACKAGE_ImageMagick=ON
cmake --build build --target smoke kcm_grub2 -j4
QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME="$d/config" build/bin/smoke "$d/build/bin/kcm_grub2.so"
