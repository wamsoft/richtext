cmake_minimum_required(VERSION 3.31)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_compile_options("$<$<AND:$<C_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:C>>:/utf-8>")
    add_compile_options("$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/utf-8>")
    add_compile_options("$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/Zc:__cplusplus>")
    project(richtext)
endif()

if(NOT TARGET minikin)
    add_subdirectory(ext/minikin)
endif()

#------------------------------------------------------------------------------
# glyphware（統一フォントエンジン）
#
# 既定バックエンド GlyphwareFontBackend の実体。親プロジェクト（krkrz umbrella）
# が既に glyphware target を提供している場合はそれを共有し、単体ビルドでは
# GLYPHWARE_DIR のソースツリーを取り込む。
#------------------------------------------------------------------------------
set(GLYPHWARE_DIR "" CACHE PATH "Path to the glyphware source tree")

if(NOT TARGET glyphware AND GLYPHWARE_DIR)
    if(NOT EXISTS "${GLYPHWARE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "GLYPHWARE_DIR does not point to a glyphware tree: ${GLYPHWARE_DIR}")
    endif()
    # glyphware は harfbuzz::harfbuzz を要求するが、minikin の ext/harfbuzz が
    # 作るのは bare `harfbuzz` と `HarfBuzz::HarfBuzz` なのでエイリアスを補う
    # （吉里吉里本体の thorvg フォークも同じ回避をしている）
    if(TARGET harfbuzz AND NOT TARGET harfbuzz::harfbuzz)
        add_library(harfbuzz::harfbuzz ALIAS harfbuzz)
    endif()
    set(GLYPHWARE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLYPHWARE_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(${GLYPHWARE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/glyphware)
endif()

#------------------------------------------------------------------------------
# richtext 共通ライブラリ（プラグインとサンプルで共有）
#------------------------------------------------------------------------------

set(RICHTEXT_LIB_SOURCES
    src/FontFace.cpp
    src/FontManager.cpp
    src/GlyphwareBackend.cpp
    src/Raster.cpp
    src/TextStyle.cpp
    src/Appearance.cpp
    src/TextLayout.cpp
    src/ParagraphLayout.cpp
    src/GlyphRenderer.cpp
    src/TextRenderer.cpp
    src/StyledLayout.cpp
    src/TagParser.cpp
    src/TextureAtlas.cpp
    src/TimingInfo.cpp
    # 縦組み（縦組み設計.md）
    src/vertical/WritingMode.cpp
    src/vertical/VerticalShaper.cpp
    src/vertical/VerticalLayout.cpp
    src/vertical/CharClass.cpp
    src/vertical/SpacingTable.cpp
    src/vertical/InlineAnnotation.cpp
    src/vertical/LineItemBuilder.cpp
    src/vertical/LineBreaker.cpp
    src/vertical/VerticalParagraphLayout.cpp
    src/vertical/BlockLayout.cpp
)

add_library(richtext_lib STATIC ${RICHTEXT_LIB_SOURCES})
target_include_directories(richtext_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/ext/minikin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/ext/minikin/libs
)
target_link_libraries(richtext_lib PUBLIC minikin)

# windows.h の min/max マクロ避け
if(MSVC)
    target_compile_definitions(richtext_lib PUBLIC NOMINMAX)
endif()

# glyphware が使える場合は既定バックエンドを有効化する。無い場合、
# richtext は FontManager::setFontBackend() でホストからバックエンドを
# 注入されないと動作しない。
if(TARGET glyphware)
    target_link_libraries(richtext_lib PUBLIC glyphware)
    target_compile_definitions(richtext_lib PUBLIC RICHTEXT_USE_GLYPHWARE)
else()
    message(STATUS "richtext: glyphware not available "
                   "(set GLYPHWARE_DIR); a font backend must be injected at runtime")
endif()

#------------------------------------------------------------------------------
# 描画用コア（任意ターゲット）
#
# 組版結果をアトラス画像と文字ごとの矩形で渡す。描画 API に依存しないので、
# ゲームエンジン等はこれだけをリンクすればよい。公開ヘッダ
# richtext/TextBlock.hpp は標準 C++ だけで閉じている。
#------------------------------------------------------------------------------

add_library(richtext_atlas STATIC src/TextBlock.cpp src/TextService.cpp)
target_link_libraries(richtext_atlas PUBLIC richtext_lib)
target_compile_features(richtext_atlas PUBLIC cxx_std_17)
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set_target_properties(richtext_atlas PROPERTIES EXCLUDE_FROM_ALL ON)
endif()

#------------------------------------------------------------------------------
# PDF backend（任意ターゲット）
#
# 組版結果（GlyphInfo 列）をそのまま PDF へ書き出す。ラスタライズ backend と
# 並列に置かれた出力先で、同じ組版結果から画面と PDF が出るようにするためのもの。
# 吉里吉里プラグインはこれをリンクしないので、独立した static library にする。
#------------------------------------------------------------------------------

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(RICHTEXT_PDF_DEFAULT ON)
else()
    set(RICHTEXT_PDF_DEFAULT OFF)
endif()
option(RICHTEXT_PDF "Build the PDF writer backend" ${RICHTEXT_PDF_DEFAULT})

if(RICHTEXT_PDF)
    add_library(richtext_pdf STATIC
        src/pdf/PdfWriter.cpp
        src/pdf/SfntInfo.cpp
    )
    target_link_libraries(richtext_pdf PUBLIC richtext_lib)
    target_compile_definitions(richtext_pdf PUBLIC RICHTEXT_USE_PDF)
endif()

#------------------------------------------------------------------------------
# サンプル実行ファイル（トップレベルプロジェクトの場合のみビルド）
#------------------------------------------------------------------------------

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_executable(sample_render sample/sample_render.cpp)
    target_link_libraries(sample_render PRIVATE richtext_lib)

    add_executable(sample_sequential sample/sample_sequential.cpp)
    target_link_libraries(sample_sequential PRIVATE richtext_lib)

    add_executable(sample_texture sample/sample_texture.cpp)
    target_link_libraries(sample_texture PRIVATE richtext_lib)

    add_executable(sample_timing sample/sample_timing.cpp)
    target_link_libraries(sample_timing PRIVATE richtext_lib)

    add_executable(sample_vertical sample/sample_vertical.cpp)
    target_link_libraries(sample_vertical PRIVATE richtext_lib)

    add_executable(sample_vertical_page sample/sample_vertical_page.cpp)
    target_link_libraries(sample_vertical_page PRIVATE richtext_lib)

    # 描画用コアの最小のサンプルと、複数スレッドのテスト（引数はフォントファイル）
    find_package(Threads REQUIRED)
    add_executable(sample_atlas sample/sample_atlas.cpp)
    target_link_libraries(sample_atlas PRIVATE richtext_atlas)
    add_executable(test_threads test/test_threads.cpp)
    target_link_libraries(test_threads PRIVATE richtext_atlas Threads::Threads)
    # 行送り・倍率・寸法・行の情報と、共有インターフェースのテスト（引数はフォントファイル）
    add_executable(test_service test/test_service.cpp)
    target_link_libraries(test_service PRIVATE richtext_atlas)

    if(RICHTEXT_PDF)
        add_executable(sample_vertical_pdf sample/sample_vertical_pdf.cpp)
        target_link_libraries(sample_vertical_pdf PRIVATE richtext_pdf)
    endif()

    add_executable(debug_bidi sample/debug_bidi.cpp)
    target_link_libraries(debug_bidi PRIVATE richtext_lib)

    #--------------------------------------------------------------------------
    # glyphware 統合 PoC（検証用・既定 OFF）
    #   cmake --preset x64-windows -DRICHTEXT_GLYPHWARE_POC=ON \
    #         -DGLYPHWARE_DIR=d:/work/kirikiri/glyphware
    #--------------------------------------------------------------------------
    option(RICHTEXT_GLYPHWARE_POC "Build the glyphware-backed MinikinFont PoC" OFF)

    if(RICHTEXT_GLYPHWARE_POC)
        if(NOT TARGET glyphware)
            message(FATAL_ERROR "RICHTEXT_GLYPHWARE_POC needs glyphware (set GLYPHWARE_DIR)")
        endif()
        add_executable(glyphware_poc sample/glyphware_poc.cpp)
        target_link_libraries(glyphware_poc PRIVATE richtext_lib glyphware)

    endif()
endif()

