set -e
V=vulkan-sdk-1.4.363.0
cd /tmp
for r in glslang SPIRV-Tools SPIRV-Headers SPIRV-Cross; do
  git clone -q --depth 1 -b $V https://github.com/KhronosGroup/$r.git
done
build() {
  cmake -S $1 -B $1/build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_LATEST_HOME/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/tmp/gpu "${@:2}"
  cmake --build $1/build
  cmake --install $1/build
}
build glslang -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF
build SPIRV-Tools -DSPIRV-Headers_SOURCE_DIR=/tmp/SPIRV-Headers -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON
build SPIRV-Cross -DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF
