#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

BUILD_DIR=""
BUILDROOT_DIR="${BUILDROOT_DIR:-}"
ZIG_TARGET="${ZIG_TARGET:-}"

# Default values
COMPILE_MODE="native"
CMAKE_SYSTEM="Linux"
CLEAN_BUILD=0
SOFT_CLEAN_BUILD=0
CMAKE_TARGET=""

clean() {
    rm -rf "$ROOT_DIR/build/"
 
    echo "==> Clean complete"
}

usage() {
    cat <<EOF
Usage:

  Native build (host kernel + host compiler):
    ./build.sh

  Buildroot build (cross-compile with buildroot environment):
    ./build.sh --buildroot /path/to/buildroot

  Clean the build directory (wipes out all build targets)
  ./build.sh --clean-all

  Do a clean build (remove existing CMake & build artifacts)
  ./build.sh --clean-build

  Do a soft-clean build (instruct CMake to do --target clean)
  ./build.sh --soft-clean-build

Examples:

  # Native build
  ./build.sh

  # Buildroot ARM build
  ./build.sh --buildroot /opt/arm-buildroot

  # Zig x86_64 Windows build
  ./build.sh --zig-custom-os win32

  # Clean the build directory
  ./build.sh --clean-all

  # Do a clean build (remove existing build artifacts)
  ./build.sh --clean-build

EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --clean-build)
            CLEAN_BUILD=1
            shift 1
            ;;
        --soft-clean-build)
            SOFT_CLEAN_BUILD=1
            shift 1
            ;;
        --buildroot)
            if [[ ! $# -gt 1 ]]; then
                echo "Expected --buildroot argument not provided"
                exit 1
            fi
            BUILDROOT_DIR="$2"
            shift 2
            ;;
        --zig-custom-os)
            if [[ ! $# -gt 1 ]]; then
                echo "Expected --zig-custom-os argument not provided"
                exit 1
            fi
            ZIG_TARGET="$2"
            shift 2
            ;;
        --clean-all)
            clean
            exit 0
            ;;
        -h)
            usage
            exit 0
            ;;
        --help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown argument: $1"
            exit 1
            ;;
    esac
done

prepare_zig_toolchain() {
    ZIG_VERSION="0.17.1"
    ZIG_ARCH="${ARCH:-$(uname -m)}"

    # Detect host platform (the platform running this script)
    HOST_OS="$(uname -s)"

    case "$HOST_OS" in
        Linux)
            ZIG_HOST_OS="linux"
            ;;
        Darwin)
            ZIG_HOST_OS="macos"
            ;;
        *)
            echo "Unsupported build host: $HOST_OS"
            exit 1
            ;;
    esac

    # Download Zig
    ZIG_ARCHIVE="zig-${ZIG_ARCH}-${ZIG_HOST_OS}-${ZIG_VERSION}.tar.xz"
    ZIG_URL="https://ziglang.org/download/${ZIG_VERSION}/${ZIG_ARCHIVE}"

    # Validate target
    case "$ZIG_TARGET" in
        linux)
            CMAKE_SYSTEM="Linux"
            ZIG_TARGET="$ZIG_ARCH-linux-musl"
            ;;
        win32)
            CMAKE_SYSTEM="Windows"
            ZIG_TARGET="$ZIG_ARCH-windows-gnu"
            ;;
        macos)
            CMAKE_SYSTEM="Darwin"
            ZIG_TARGET="$ZIG_ARCH-macos"
            ;;
        *)
            echo "Unknown ZIG_TARGET - should be linux, win32 or macos"
            exit 1
            ;;
    esac

    BUILD_DIR="$ROOT_DIR/build/$ZIG_TARGET"
    ZIG_TOOLCHAIN_DIR="$BUILD_DIR/toolchain"
    mkdir -p "$ZIG_TOOLCHAIN_DIR"
    ZIG="$ZIG_TOOLCHAIN_DIR/zig"

    if [[ ! -x "$ZIG" ]]; then
        echo "Downloading Zig $ZIG_VERSION..."

        TMP_DIR="$(mktemp -d)"
        trap 'rm -rf "$TMP_DIR"' EXIT

        curl -fL "$ZIG_URL" -o "$TMP_DIR/$ZIG_ARCHIVE"

        mkdir -p "$ZIG_TOOLCHAIN_DIR"
        tar -xf "$TMP_DIR/$ZIG_ARCHIVE" \
            -C "$TMP_DIR" \
            --strip-components=1

        cp "$TMP_DIR/zig" "$ZIG"
        cp -r "$TMP_DIR/lib" "$ZIG_TOOLCHAIN_DIR/"
        cp -r "$TMP_DIR/doc" "$ZIG_TOOLCHAIN_DIR/" 2>/dev/null || true
    fi

    echo "Using Zig:"
    "$ZIG" version

    # Create compiler wrappers
    CC="$ZIG_TOOLCHAIN_DIR/zig-cc"
    CXX="$ZIG_TOOLCHAIN_DIR/zig-cxx"

    cat << EOF > $CC
#!/usr/bin/env bash
exec $ZIG cc -target "$ZIG_TARGET" "\$@"
EOF
    
    cat << EOF > $CXX
#!/usr/bin/env bash
exec $ZIG c++ -target "$ZIG_TARGET" "\$@"
EOF

    chmod +x "$CC" "$CXX"
}

echo "==> Configuring"

# --------------------------------------------------
# Native vs Cross-compiler vs Buildroot mode
# --------------------------------------------------
if [[ -n "$ZIG_TARGET" && -n "$BUILDROOT_DIR" ]]; then
    echo "Can't select buildroot and zig-custom-os at the same time"
    exit 1
fi

if [[ -n "$BUILDROOT_DIR" ]]; then
    COMPILE_MODE="buildroot"
    LINUX_VER=$(ls "$BUILDROOT_DIR/output/build/" | grep '^linux')
    if [[ $? -ne 0 || -z "$LINUX_VER" ]]; then
        echo "Could not find Linux version for buildroot environment"
        exit 1
    fi

    BUILDROOT_ARCH=$(grep '^BR2_ARCH=' "$BUILDROOT_DIR/.config" | sed 's/BR2_ARCH="\(.*\)"/\1/')
    if [[ $? -ne 0 || -z "$BUILDROOT_ARCH" ]]; then
        echo "Could not determine Buildroot architecture"
        exit 1
    fi
    BUILD_DIR="$ROOT_DIR/build/$BUILDROOT_ARCH-$LINUX_VER"

elif [[ -n "$ZIG_TARGET" ]]; then
    COMPILE_MODE="zig"
    prepare_zig_toolchain
else
    COMPILE_MODE="native"
    BUILD_DIR="$ROOT_DIR/build/$(uname -m)-linux-$(uname -r)"

fi

if [[ ! -n $BUILD_DIR ]]; then
    echo "BUILD_DIR is not set"
    exit 1
fi

if [[ $CLEAN_BUILD == 1 ]]; then
    find $BUILD_DIR -mindepth 1 -maxdepth 1 ! -name 'toolchain' -exec rm -rf -- {} +
fi


# Now is a good time to download the submodules, before doing anything else
echo "Git submodule fetching in progress, please wait!"
if command -v git >/dev/null 2>&1; then
    git -C $ROOT_DIR submodule update --init --recursive
else
    echo "Git is not installed or not available in PATH."
    exit 1
fi

# --------------------------------------------------
# Toolchain selection & Configure CMake
# --------------------------------------------------

if [[ $COMPILE_MODE == "native" ]]; then
    echo "Using native toolchain (gcc/g++)"

    CC="${CC:-gcc}"
    CXX="${CXX:-g++}"

    # Equivalent to:
    # execute_process(COMMAND uname -m ...)
    TOOLCHAIN_PREFIX="$(uname -m)"
    cmake \
        -S "$ROOT_DIR" \
        -B "$BUILD_DIR" \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_CXX_COMPILER="$CXX"

elif [[ $COMPILE_MODE == "buildroot" ]]; then
    echo "Using Buildroot toolchain"

    TOOLCHAIN_FILE="${BUILDROOT_DIR}/output/host/share/buildroot/toolchainfile.cmake"

    if [[ ! -f "$TOOLCHAIN_FILE" ]]; then
        echo "ERROR: Buildroot toolchain file not found:"
        echo "       $TOOLCHAIN_FILE"
        exit 1
    fi

    # Find *-gcc in Buildroot's toolchain directory, including symlinks
    GCC="$(find "${BUILDROOT_DIR}/output/host/usr/bin" \
        -maxdepth 1 \
        -type f -o -type l \
        -name '*-gcc' \
        -print -quit)"

    if [[ -z "$GCC" ]]; then
        echo "ERROR: Could not find Buildroot gcc compiler"
        exit 1
    fi

    GCC_NAME="$(basename "$GCC")"

    # Equivalent to removing -gcc
    TOOLCHAIN_PREFIX="${GCC_NAME%-gcc}"

    echo "Toolchain file: ${TOOLCHAIN_FILE}"
    echo "Toolchain prefix: ${TOOLCHAIN_PREFIX}"

    # The Buildroot toolchain file normally handles CC/CXX,
    # so we don't need to explicitly set them here.
    cmake \
        -S "$ROOT_DIR" \
        -B "$BUILD_DIR" \
        -DBUILDROOT_DIR=${BUILDROOT_DIR} \
        -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_FILE} \
        -DTOOLCHAIN_PREFIX=${TOOLCHAIN_PREFIX}

elif [[ $COMPILE_MODE == "zig" ]]; then
    cmake \
        -S "$ROOT_DIR" \
        -B "$BUILD_DIR" \
        -DCMAKE_SYSTEM_NAME="$CMAKE_SYSTEM" \
        -DCMAKE_SYSTEM_PROCESSOR="$ZIG_ARCH" \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_CXX_COMPILER="$CXX"

else
    echo "Unknown compile mode"
    exit 1;
fi

# --------------------------------------------------
# Build
# --------------------------------------------------

if [[ $SOFT_CLEAN_BUILD == 1 ]]; then
    cmake --build "$BUILD_DIR" --clean-first
else
    cmake --build "$BUILD_DIR"
fi

echo "================================"
echo "Build completed successfully!"
echo "Output directory: $BUILD_DIR"
echo "================================"
