cmake_minimum_required(VERSION 3.20)
project(FeatherCapture LANGUAGES C CXX RC)

# 버전: CI가 -DFE_VERSION=0.1.N 으로 넘겨줌
set(FE_VERSION "0.1.0" CACHE STRING "프로그램 버전")
string(REPLACE "." ";" _fe_ver_list "${FE_VERSION}")
list(GET _fe_ver_list 0 FE_VER_MAJOR)
list(GET _fe_ver_list 1 FE_VER_MINOR)
list(GET _fe_ver_list 2 FE_VER_PATCH)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  # 정적 런타임: 설치할 때 VC++ 재배포 패키지가 필요 없도록
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/W3> $<$<COMPILE_LANGUAGE:CXX>:/permissive->
                      $<$<COMPILE_LANGUAGE:CXX>:/EHsc> /MP)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-finput-charset=UTF-8> $<$<COMPILE_LANGUAGE:CXX>:-fexec-charset=UTF-8>)
endif()
add_compile_definitions(UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00
  FE_VERSION="${FE_VERSION}" FE_VER_MAJOR=${FE_VER_MAJOR} FE_VER_MINOR=${FE_VER_MINOR} FE_VER_PATCH=${FE_VER_PATCH})

# 외부 C 라이브러리: SQLite(공용 색인, FTS5), quirc(QR)
add_library(fc_sqlite STATIC third_party/sqlite/sqlite3.c)
target_compile_definitions(fc_sqlite PRIVATE SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION SQLITE_DQS=0
  SQLITE_DEFAULT_WAL_SYNCHRONOUS=1 SQLITE_DEFAULT_MEMSTATUS=0)
add_library(fc_quirc STATIC third_party/quirc/quirc.c third_party/quirc/decode.c third_party/quirc/identify.c third_party/quirc/version_db.c)
if(MSVC)
  target_compile_options(fc_sqlite PRIVATE /w)
  target_compile_options(fc_quirc PRIVATE /w)
endif()

set(CORE_SOURCES src/util.cpp src/gfx.cpp src/image.cpp src/settings.cpp src/stitch.cpp src/docs.cpp src/pii.cpp
  src/ocr.cpp src/index.cpp src/store.cpp src/ocrq.cpp src/annot.cpp src/imgtools.cpp src/hwp.cpp src/pptx.cpp src/translate.cpp
  src/clip.cpp src/qr.cpp src/aitools.cpp)

set(WIN_LIBS crypt32 d2d1 dwrite windowscodecs ole32 oleaut32 shell32 shlwapi comctl32 uuid user32 gdi32 advapi32 dwmapi uxtheme
  bcrypt shcore winhttp oleacc msimg32 version)

# 핵심 자동 시험
add_executable(test_core tests/test_core.cpp ${CORE_SOURCES})
target_sources(test_core PRIVATE aimodule/aimodule.cpp)
target_link_libraries(test_core PRIVATE fc_sqlite fc_quirc ${WIN_LIBS})
if(MSVC)
  target_link_libraries(test_core PRIVATE windowsapp)
  target_compile_options(test_core PRIVATE /bigobj)
else()
  target_link_options(test_core PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()
enable_testing()
add_test(NAME core COMMAND test_core)

# 프로그램
if(EXISTS "${CMAKE_SOURCE_DIR}/src/main.cpp")
  set(UI_SOURCES src/main.cpp src/app.cpp src/ui.cpp src/prompt.cpp src/capture.cpp src/overlay.cpp src/editor.cpp src/pin.cpp
    src/toast.cpp src/panel.cpp src/library.cpp src/settingswnd.cpp src/scroll.cpp src/steps.cpp src/watch.cpp src/compare.cpp
    src/drawboard.cpp src/rewind.cpp)
  set(_existing_ui "")
  foreach(_f ${UI_SOURCES})
    if(EXISTS "${CMAKE_SOURCE_DIR}/${_f}")
      list(APPEND _existing_ui ${_f})
    endif()
  endforeach()
  add_executable(FeatherCapture WIN32 ${_existing_ui} ${CORE_SOURCES} res/app.rc)
  target_link_libraries(FeatherCapture PRIVATE fc_sqlite fc_quirc ${WIN_LIBS})
  if(MSVC)
    target_link_libraries(FeatherCapture PRIVATE windowsapp)
    target_compile_options(FeatherCapture PRIVATE /bigobj)
    target_link_options(FeatherCapture PRIVATE /MANIFEST:NO)
  else()
    target_link_options(FeatherCapture PRIVATE -municode -static -static-libgcc -static-libstdc++)
  endif()
endif()

# AI 편집 도구 (선택 설치 모듈)
if(EXISTS "${CMAKE_SOURCE_DIR}/aimodule/aimodule.cpp")
  add_library(FeatherCaptureAI SHARED aimodule/aimodule.cpp)
  if(NOT MSVC)
    target_link_options(FeatherCaptureAI PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
endif()

# ── 설치 프로그램 (MSI를 먼저 만든 뒤 -DFE_SETUP_MSI=<경로> 로 다시 구성해 빌드) ──
set(FE_SETUP_MSI "" CACHE FILEPATH "설치 프로그램 안에 넣을 MSI")
set(FE_SETUP_FONTS "${CMAKE_BINARY_DIR}/setup-fonts" CACHE PATH "설치 화면용 작은 글꼴 폴더")
if(FE_SETUP_MSI)
  file(TO_CMAKE_PATH "${FE_SETUP_MSI}" FE_SETUP_MSI_RC)
  file(TO_CMAKE_PATH "${FE_SETUP_FONTS}" FE_SETUP_FONTS_RC)
  configure_file(setup/assets.rc.in ${CMAKE_BINARY_DIR}/setup_assets.rc @ONLY)
  add_executable(FeatherCaptureSetup WIN32 setup/setup.cpp src/gfx.cpp src/ui.cpp src/util.cpp setup/setup.rc)
  set_source_files_properties(setup/setup.rc PROPERTIES
    OBJECT_DEPENDS "${FE_SETUP_MSI}"
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/res;${CMAKE_SOURCE_DIR}/setup;${CMAKE_BINARY_DIR}")
  target_link_libraries(FeatherCaptureSetup PRIVATE ${WIN_LIBS} msi)
  if(MSVC)
    target_link_options(FeatherCaptureSetup PRIVATE /MANIFEST:NO)
  else()
    target_link_options(FeatherCaptureSetup PRIVATE -municode -static -static-libgcc -static-libstdc++)
  endif()
endif()
