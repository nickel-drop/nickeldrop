#!/bin/sh
# Builds the NickelDrop mod into mod/build/qt<N>/ and copies the package to dist/:
#
#   sh mod/build.sh 6   firmware 5.18 and 6.x (Qt 6): Kobo.tgz     -> dist/nickeldrop-Kobo.tgz
#   sh mod/build.sh 5   firmware 4.x from 4.23 (Qt 5.2): KoboRoot.tgz -> dist/nickeldrop-KoboRoot.tgz
#
# Needs Docker (or Podman: CONTAINER_ENGINE=podman) on Linux, in WSL, or in GitHub Actions.
# The SDK images are the kobuild ones the Qt6 NickelMenu fork and NickelModManager build with,
# pinned by digest.
set -eu

qt=${1:-6}
tools=""
case "$qt" in
6)
    image=ghcr.io/nicoverbruggen/kobuild:qt6-v0.5.3@sha256:b939301323e1bed0bf6b0bee43b8791db2efdf01231d4245c1f972d57433644a
    package=Kobo.tgz; target=kobo; readelf=arm-linux-gnueabihf-readelf ;;
5)
    image=ghcr.io/nicoverbruggen/kobuild:qt5-v0.5.3@sha256:cfb68715d110d02e91df589f1e8940e9781a91d88b2aaee536f5f3830876fb25
    package=KoboRoot.tgz; target=koboroot; readelf=arm-linux-gnueabihf-readelf
    # This image has no NickelTC: Ubuntu's GCC 11, wrapped (in /tc/qt5/bin) to use NickelTC's
    # glibc, GCC 4.9 headers and Qt 5.2 sysroot, as its own CMake toolchain file does.
    tools="CROSS_COMPILE=arm-linux-gnueabihf- CC=/tc/qt5/bin/gcc CXX=/tc/qt5/bin/g++ PKG_CONFIG=pkg-config
        AR=arm-linux-gnueabihf-ar RANLIB=arm-linux-gnueabihf-ranlib MOC=/tc/qt5/sysroot/usr/bin/moc
        RCC=/tc/qt5/sysroot/usr/bin/rcc" ;;
*)
    echo "usage: build.sh 5|6" >&2; exit 2 ;;
esac

root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
engine=${CONTAINER_ENGINE:-docker}
output="$root/build/qt$qt"
mkdir -p "$output"

set --
if [ "$("$engine" info --format '{{.Host.Security.Rootless}}' 2>/dev/null || true)" = true ]; then
    set -- --userns=keep-id
fi
"$engine" run --rm --network none "$@" --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -e QT="$qt" -e PACKAGE="$package" -e TARGET="$target" -e READELF="$readelf" -e TOOLS="$tools" \
    -v "$root:/src:ro,z" -v "$output:/work:rw,z" -w /work --entrypoint sh "$image" -ec '
    scratch=$(mktemp -d /work/source.XXXXXX)
    trap '\''rm -rf "$scratch"'\'' EXIT HUP INT TERM
    rm -f "/work/$PACKAGE" /work/libNickelDrop.so
    cp -R /src/Makefile /src/src /src/NickelHook "$scratch/"
    cd "$scratch"
    if [ "$QT" = 5 ]; then export PKG_CONFIG_LIBDIR=/tc/qt5/sysroot/usr/lib/pkgconfig; fi
    make NH_QT_MAJOR=$QT $TOOLS clean
    make NH_QT_MAJOR=$QT $TOOLS -j2 all
    make NH_QT_MAJOR=$QT $TOOLS strip
    make NH_QT_MAJOR=$QT $TOOLS $TARGET
    $READELF -d src/libNickelDrop.so | grep -E "NEEDED|SONAME" || true
    tar -tzvf "$PACKAGE"
    cp src/libNickelDrop.so "$PACKAGE" /work/
    '
# The site build takes it from dist/ (and the installer compares the version with
# .adds/nickeldrop/mod-installed).
dist="$root/../dist"
mkdir -p "$dist"
cp "$output/$package" "$dist/nickeldrop-$package"
sed -n 's/^VERSION ?= //p' "$root/Makefile" > "$dist/nickeldrop-version"
echo "Built $output/$package (copied to dist/nickeldrop-$package)"
