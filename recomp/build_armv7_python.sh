#!/usr/bin/env bash
# Build the CPython runtime used by the experimental Android ARMv7 package.
set -euo pipefail

ndk=$(realpath "${1:?Usage: build_armv7_python.sh NDK_DIRECTORY WORK_DIRECTORY}")
work=$(realpath -m "${2:?Specify a working directory}")
tools="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
test -x "$tools/armv7a-linux-androideabi29-clang"
mkdir -p "$work"
cd "$work"

version=3.14.2
archive="Python-$version.tar.xz"
if [[ ! -f "$archive" ]]; then
    curl -fL "https://www.python.org/ftp/python/$version/$archive" -o "$archive"
fi
printf '%s  %s\n' ce543ab854bc256b61b71e9b27f831ffd1bfd60a479d639f8be7f9757cf573e9 "$archive" | sha256sum -c
if [[ ! -d "Python-$version" ]]; then
    tar xf "$archive"
fi
src="$work/Python-$version"
mkdir -p native armv7
jobs="${JOBS:-8}"
suffix=.cpython-314-arm-linux-androideabi.so
modules=(_struct _sha1 _sha2 _sha3 _md5 _blake2 math _random _bisect binascii zlib)
targets=()
for module in "${modules[@]}"; do
    targets+=("Modules/$module$suffix")
done

(
    cd native
    if [[ ! -f Makefile ]]; then
        "$src/configure" --without-ensurepip
    fi
    make -j"$jobs"
)
(
    cd armv7
    if [[ ! -f Makefile ]]; then
        CC="$tools/armv7a-linux-androideabi29-clang" \
        CXX="$tools/armv7a-linux-androideabi29-clang++" \
        AR="$tools/llvm-ar" RANLIB="$tools/llvm-ranlib" READELF="$tools/llvm-readelf" \
        LDFLAGS="-Wl,-z,max-page-size=16384" \
        ac_cv_file__dev_ptmx=yes ac_cv_file__dev_ptc=no \
        "$src/configure" --host=arm-linux-androideabi --build="$("$src/config.guess")" \
            --with-build-python="$work/native/python" --prefix=/usr \
            --enable-shared --without-ensurepip
    fi
    make -j"$jobs" libpython3.14.so "${targets[@]}"
)

# Package the interpreter, public headers, standard library and dynamic modules.
# The target interpreter cannot execute on the build host.
payload="$work/prefix"
mkdir -p "$payload/include/python3.14" "$payload/lib/python3.14/lib-dynload"
cp -L "$work/armv7/libpython3.14.so" "$payload/lib/"
cp "$src"/Include/*.h "$work/armv7/pyconfig.h" "$payload/include/python3.14/"
cp -R "$src/Include/cpython" "$payload/include/python3.14/"
cp -R "$src/Lib/." "$payload/lib/python3.14/"
cp "$src/LICENSE" "$payload/lib/python3.14/LICENSE.txt"
for target in "${targets[@]}"; do
    cp "$work/armv7/$target" "$payload/lib/python3.14/lib-dynload/"
done
"$tools/llvm-strip" --strip-debug "$payload/lib/libpython3.14.so" \
    "$payload/lib/python3.14/lib-dynload/"*.so
tar czf "$work/python-$version-armv7a-linux-android.tar.gz" ./prefix
