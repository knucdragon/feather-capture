#!/bin/sh
# 로컬 확인용 MinGW 교차 빌드 (CI는 MSVC) — tools/build_mingw.sh [test|app|all]
set -e
cd "$(dirname "$0")/.."
OUT=build-mingw
mkdir -p $OUT
CXX=x86_64-w64-mingw32-g++
CC=x86_64-w64-mingw32-gcc
DEFS="-DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DFE_VERSION=\"0.1.0\" -DFE_VER_MAJOR=0 -DFE_VER_MINOR=1 -DFE_VER_PATCH=0"
CXXFLAGS="-std=c++20 -O1 -g0 -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wall -Wno-unknown-pragmas -Wno-missing-field-initializers -Wno-cast-function-type"
LIBS="-lcrypt32 -ld2d1 -ldwrite -lwindowscodecs -lole32 -loleaut32 -lshell32 -lshlwapi -lcomctl32 -luuid -luser32 -lgdi32 -ladvapi32 -ldwmapi -luxtheme -lbcrypt -lshcore -lwinhttp -lmsimg32 -lversion"
if [ ! -f $OUT/sqlite3.o ]; then
  $CC -O2 -c third_party/sqlite/sqlite3.c -o $OUT/sqlite3.o -DSQLITE_ENABLE_FTS5 -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DQS=0
fi
if [ ! -f $OUT/quirc.o ]; then
  for f in quirc decode identify version_db; do $CC -O2 -c third_party/quirc/$f.c -o $OUT/q_$f.o; done
  touch $OUT/quirc.o
fi
CORE="src/util.cpp src/gfx.cpp src/image.cpp src/settings.cpp src/stitch.cpp src/docs.cpp src/pii.cpp src/ocr.cpp src/index.cpp src/store.cpp src/ocrq.cpp src/annot.cpp src/imgtools.cpp src/hwp.cpp src/pptx.cpp src/translate.cpp src/clip.cpp src/qr.cpp src/aitools.cpp"
UI="src/main.cpp src/app.cpp src/ui.cpp src/prompt.cpp src/capture.cpp src/overlay.cpp src/editor.cpp src/pin.cpp src/toast.cpp src/panel.cpp src/library.cpp src/settingswnd.cpp src/scroll.cpp src/steps.cpp src/watch.cpp src/compare.cpp src/drawboard.cpp src/rewind.cpp"
QUIRC="$OUT/q_quirc.o $OUT/q_decode.o $OUT/q_identify.o $OUT/q_version_db.o"
what=${1:-all}
if [ "$what" = test ] || [ "$what" = all ]; then
  $CXX $DEFS $CXXFLAGS -municode tests/test_core.cpp aimodule/aimodule.cpp $CORE $OUT/sqlite3.o $QUIRC -o $OUT/test_core.exe $LIBS -static -static-libgcc -static-libstdc++
  echo "test_core.exe ok"
fi
if [ "$what" = app ] || [ "$what" = all ]; then
  x86_64-w64-mingw32-windres -c 65001 -Ires $DEFS res/app.rc -O coff -o $OUT/app_res.o
  $CXX $DEFS $CXXFLAGS -mwindows -municode $UI $CORE $OUT/sqlite3.o $QUIRC $OUT/app_res.o -o $OUT/FeatherCapture.exe $LIBS -static -static-libgcc -static-libstdc++ 2>&1 | grep -v "warning: .* LCS_sRGB" || true
  $CXX -std=c++20 -O2 -shared aimodule/aimodule.cpp -o $OUT/FeatherCaptureAI.dll -static -static-libgcc -static-libstdc++
  ls -la $OUT/FeatherCapture.exe $OUT/FeatherCaptureAI.dll
fi
