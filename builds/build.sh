#!/bin/sh
# Makes the programs in this folder again. Run it on Linux, for x86-64:
#
#     builds/build.sh                       all of them
#     builds/build.sh windows/x86-64-v3     just these
#
# The Windows ones need https://github.com/mstorsjo/llvm-mingw in the PATH, and Wine.
# Further arguments for CMake can be in CMAKE_ARGS. Each program is only copied here if it
# passes the tests.
set -e
cd "$(dirname "$0")/.."
work=$PWD/build/releases
[ $# -gt 0 ] || set -- linux/x86-64 linux/x86-64-v3 windows/x86-64 windows/x86-64-v3

for target; do
    system=${target%%/*} isa=${target#*/}
    run= suffix= toolchain= strip=strip
    case $system in
    linux) ;;
    windows)
        run=wine suffix=.exe strip=llvm-strip
        toolchain=-DCMAKE_TOOLCHAIN_FILE=cmake/windows.cmake
        ;;
    *)
        echo "Unknown system: $system" >&2
        exit 1
        ;;
    esac
    echo "== $target"
    # Without --fresh, a run that failed here can leave settings behind that turn off optimization.
    cmake --fresh -B "$work/$target" -G Ninja -DCMAKE_BUILD_TYPE=Release -DDESMIC_STANDALONE=ON \
        -DDESMIC_ISA="$isa" $toolchain $CMAKE_ARGS > /dev/null
    cmake --build "$work/$target"
    $run "$work/$target/desmic_tests$suffix"
    mkdir -p "builds/$target"
    $strip -o "builds/$target/desmic$suffix" "$work/$target/desmic$suffix"
done
