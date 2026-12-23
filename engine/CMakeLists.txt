cmake_minimum_required(VERSION 3.22)

project("Lithic3D")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(DEFINED IOS_SIMULATOR)
  message("Configuring project for iOS Simulator")
endif()

if(PLATFORM_ANDROID)
  file(REMOVE "${PROJECT_SOURCE_DIR}/src/android/src/release/google-services.json")

  if(DEFINED GAME_FIREBASE_CONFIG AND NOT GAME_FIREBASE_CONFIG STREQUAL "")
    file(COPY "${GAME_PROJECT_DIRECTORY}/${GAME_FIREBASE_CONFIG}"
      DESTINATION "${PROJECT_SOURCE_DIR}/src/android/src/release/")
  endif()

  add_custom_target(
    link_data_to_assets ALL
    COMMAND ${CMAKE_COMMAND} -E create_symlink ${GAME_PROJECT_DIRECTORY}/data "${PROJECT_SOURCE_DIR}/platform/android/data/src/main/assets"
  )

  add_custom_target(
    link_icons_android ALL
    COMMAND ${CMAKE_COMMAND} -E create_symlink ${GAME_PROJECT_DIRECTORY}/icons/android "${PROJECT_SOURCE_DIR}/src/android/src/main/res"
  )

  set(GRADLE_COMMAND "${PROJECT_SOURCE_DIR}/platform/android/gradlew"
    "--info"
    "bundle${CMAKE_BUILD_TYPE}"
    "-PgameShortName=${GAME_SHORT_NAME}"
    "-PgameBundleId=${GAME_BUNDLE_IDENTIFIER}"
    "-PgameProjectDir=${GAME_PROJECT_DIRECTORY}"
    "-PgameVersionMajor=${GAME_VERSION_MAJOR}"
    "-PgameVersionMinor=${GAME_VERSION_MINOR}")
  if(DEFINED GAME_FIREBASE_CONFIG AND NOT GAME_FIREBASE_CONFIG STREQUAL "" AND CMAKE_BUILD_TYPE STREQUAL Release)
    list(APPEND GRADLE_COMMAND
      "-PgameUseFirebase=true"
      "uploadCrashlyticsSymbolFile${CMAKE_BUILD_TYPE}"
    )
  endif()

  add_custom_target(android_bundle ALL
    COMMAND ${GRADLE_COMMAND}
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/platform/android"
    USES_TERMINAL
    COMMENT "Running Gradle build with command ${GRADLE_COMMAND}"
  )
else()
  add_subdirectory("core")
  add_subdirectory("${GAME_PROJECT_DIRECTORY}" "${GAME_SHORT_NAME}")

  set(EXE_TARGET "${GAME_SHORT_NAME}")

  if(PLATFORM_LINUX)
    set(SRCS
      "${PROJECT_SOURCE_DIR}/src/default/audio_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/file_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/product_activation.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/drm.cpp"
      "${PROJECT_SOURCE_DIR}/src/linux/platform_paths.cpp"
      "${PROJECT_SOURCE_DIR}/third_party/stb_vorbis/stb_vorbis.cpp"
    )

    if(DIRECT_TO_DISPLAY)
      list(APPEND SRCS
        "${PROJECT_SOURCE_DIR}/src/pi5/application.cpp"
        "${PROJECT_SOURCE_DIR}/src/pi5/vulkan_window_delegate.cpp"
      )
      add_executable(${EXE_TARGET} ${SRCS})
      target_link_libraries(${EXE_TARGET} PRIVATE
        evdev
      )
    else()
      find_package(glfw3 REQUIRED)
      list(APPEND SRCS
        "${PROJECT_SOURCE_DIR}/src/default/application.cpp"
        "${PROJECT_SOURCE_DIR}/src/default/vulkan_window_delegate.cpp"
      )
      add_executable(${EXE_TARGET} ${SRCS})
      target_link_libraries(${EXE_TARGET} PRIVATE
        glfw
      )
    endif()

    if (CPU_PROFILE)
      target_link_libraries(${EXE_TARGET} PRIVATE
        -Wl,--no-as-needed -lprofiler -Wl,--as-needed
      )
    endif()
  elseif(PLATFORM_WINDOWS)
    find_package(glfw3 REQUIRED)
    add_executable(${EXE_TARGET}
      "${PROJECT_SOURCE_DIR}/src/default/application.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/audio_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/file_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/product_activation.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/drm.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/vulkan_window_delegate.cpp"
      "${PROJECT_SOURCE_DIR}/src/windows/platform_paths.cpp"
      "${PROJECT_SOURCE_DIR}/third_party/stb_vorbis/stb_vorbis.cpp"
    )
    set_target_properties(${EXE_TARGET} PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release>)
    target_link_libraries(${EXE_TARGET} PRIVATE
      glfw
      winmm
    )
  elseif(PLATFORM_OSX)
    find_package(glfw3 REQUIRED)
    add_executable(${EXE_TARGET}
      "${PROJECT_SOURCE_DIR}/src/default/application.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/audio_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/file_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/product_activation.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/drm.cpp"
      "${PROJECT_SOURCE_DIR}/src/default/vulkan_window_delegate.cpp"
      "${PROJECT_SOURCE_DIR}/src/linux/platform_paths.cpp"
      "${PROJECT_SOURCE_DIR}/third_party/stb_vorbis/stb_vorbis.cpp"
    )
    set_target_properties(${EXE_TARGET} PROPERTIES
      MACOSX_BUNDLE TRUE
      MACOSX_BUNDLE_GUI_IDENTIFIER "${GAME_DISPLAY_NAME}"
      MACOSX_BUNDLE_BUNDLE_NAME "${GAME_DISPLAY_NAME}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      MACOSX_BUNDLE_ICON_FILE "app.icns"

      # TODO: Remove info.plist file?
#      XCODE_ATTRIBUTE_PRODUCT_NAME              "MyApp"
#      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.example.myapp"
#      XCODE_ATTRIBUTE_MARKETING_VERSION         "${PROJECT_VERSION}"
#      XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION   "${BUILD_VERSION}"
#      XCODE_ATTRIBUTE_GENERATE_INFOPLIST_FILE   YES
#      XCODE_ATTRIBUTE_INFOPLIST_FILE            ""
#      XCODE_ATTRIBUTE_INFOPLIST_KEY_CFBundleDisplayName       "My Cool Game"
#      XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games"
#      XCODE_ATTRIBUTE_INFOPLIST_KEY_NSPrincipalClass          "NSApplication"
#      XCODE_ATTRIBUTE_INFOPLIST_KEY_NSMainStoryboardFile      "Main"
#      XCODE_ATTRIBUTE_INFOPLIST_KEY_NSHumanReadableCopyright  "(c)2023 Example Co."
    )
    target_link_libraries(${EXE_TARGET} PRIVATE
      glfw
      "-framework OpenAL"
    )
  elseif(PLATFORM_IOS)
    set(LAUNCH_STORYBOARD ${CMAKE_CURRENT_SOURCE_DIR}/platform/ios/LaunchScreen.storyboard)
    set(LAUNCH_STORYBOARDC ${CMAKE_CURRENT_BINARY_DIR}/LaunchScreen.storyboardc)

    add_custom_command(
      OUTPUT ${LAUNCH_STORYBOARDC}
      COMMAND ibtool --errors --warnings --notices --output-format human-readable-text
        --compile ${LAUNCH_STORYBOARDC} ${LAUNCH_STORYBOARD}
      DEPENDS ${LAUNCH_STORYBOARD}
      COMMENT "Compiling LaunchScreen.storyboard"
    )

    list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/platform/ios/cmake")
    set(MACOSX_BUNDLE_BUNDLE_NAME "${GAME_DISPLAY_NAME}")
    set(MACOSX_BUNDLE_BUNDLE_VERSION "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}")
    set(MACOSX_BUNDLE_GUI_IDENTIFIER "%{GAME_BUNDLE_IDENTIFIER}")
    set(MACOSX_BUNDLE_LONG_VERSION_STRING "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}")
    set(MACOSX_BUNDLE_SHORT_VERSION_STRING "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}")
    set(AUDIO_SYSTEM_CPP "${PROJECT_SOURCE_DIR}/src/default/audio_system.cpp")
    if(DEFINED IOS_SIMULATOR)
      set(AUDIO_SYSTEM_CPP "${PROJECT_SOURCE_DIR}/src/ios_sim/audio_system.cpp")
    endif()
    add_executable(${EXE_TARGET} MACOSX_BUNDLE
      "${PROJECT_SOURCE_DIR}/src/ios/wrapper.mm"
      "${PROJECT_SOURCE_DIR}/src/default/file_system.cpp"
      "${PROJECT_SOURCE_DIR}/src/ios/application.cpp"
      "${PROJECT_SOURCE_DIR}/src/ios/platform_paths.cpp"
      "${PROJECT_SOURCE_DIR}/src/ios/vulkan_window_delegate.mm"
      "${AUDIO_SYSTEM_CPP}"
      "${PROJECT_SOURCE_DIR}/third_party/stb_vorbis/stb_vorbis.cpp"
      "${GAME_PROJECT_DIRECTORY}/data"
      "$ENV{VULKAN_SDK}/../iOS/share/vulkan"
      "${LAUNCH_STORYBOARDC}"
      "${GAME_PROJECT_DIRECTORY}/icons/ios/Assets.xcassets"
    )
    set_source_files_properties(
      "$ENV{VULKAN_SDK}/../iOS/share/vulkan"
      "${GAME_PROJECT_DIRECTORY}/data"
      "${LAUNCH_STORYBOARDC}"
      "${GAME_PROJECT_DIRECTORY}/icons/ios/Assets.xcassets"
      PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources
    )
    target_link_libraries(${EXE_TARGET} PRIVATE
      "-framework UIKit"
      "-framework Foundation"
      "-framework CoreGraphics"
      "-framework Metal"
      "-framework QuartzCore"
      "-framework IOKit"
      "-framework IOSurface"
      "-framework GameController"
    )
    set(CMAKE_OSX_DEPLOYMENT_TARGET "26.1" CACHE STRING "Minimum OS X deployment version" FORCE)
    set(CMAKE_XCODE_GENERATE_SCHEME "TRUE")
    set(CMAKE_XCODE_SCHEME_ENABLE_GPU_API_VALIDATION "FALSE")
    set(CMAKE_XCODE_SCHEME_ENABLE_GPU_FRAME_CAPTURE_MODE "DISABLED")
    set_target_properties(${EXE_TARGET} PROPERTIES
      BUNDLE_IDENTIFIER "${GAME_BUNDLE_IDENTIFIER}"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${GAME_BUNDLE_IDENTIFIER}"
      XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "YES"
      XCODE_ATTRIBUTE_CLANG_ENABLE_MODULES "YES"
      XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
      XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
      #XCODE_ATTRIBUTE_ONLY_ACTIVE_ARCH "NO" # Comment out for simulator
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${GAME_APPLE_TEAM_ID}"
      XCODE_EMBED_FRAMEWORKS "${Vulkan_MoltenVK_LIBRARY};${Vulkan_LIBRARY}" #${Vulkan_Layer_VALIDATION}
      XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY "YES"
      XCODE_EMBED_FRAMEWORKS_REMOVE_HEADERS_ON_COPY "YES"
      XCODE_ATTRIBUTE_SKIP_INSTALL "NO"
      XCODE_ATTRIBUTE_INSTALL_PATH "$(LOCAL_APPS_DIR)"
      XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
      XCODE_ATTRIBUTE_DEAD_CODE_STRIPPING "NO"
      XCODE_ATTRIBUTE_PRODUCT_NAME              "${GAME_SHORT_NAME}"
      XCODE_ATTRIBUTE_MARKETING_VERSION         "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION   "${GAME_VERSION_MAJOR}.${GAME_VERSION_MINOR}"
      XCODE_ATTRIBUTE_GENERATE_INFOPLIST_FILE   YES
      XCODE_ATTRIBUTE_INFOPLIST_FILE            "${CMAKE_CURRENT_SOURCE_DIR}/platform/ios/Info.plist"
      XCODE_ATTRIBUTE_INFOPLIST_KEY_CFBundleDisplayName       "${GAME_DISPLAY_NAME}"
      XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games"
      XCODE_ATTRIBUTE_INFOPLIST_KEY_NSHumanReadableCopyright  "${GAME_COPYRIGHT_STRING}"
    )
  endif()

  if(NOT PLATFORM_IOS) # TODO: Need this for iOS?
    set_target_properties(${EXE_TARGET}
      PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/${GAME_SHORT_NAME}"
        LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/${GAME_SHORT_NAME}"
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/${GAME_SHORT_NAME}"
    )
  endif()

  target_link_libraries(${EXE_TARGET} PRIVATE game)

  add_custom_target(
    link_data ALL
    COMMAND ${CMAKE_COMMAND} -E create_symlink ${GAME_PROJECT_DIRECTORY}/data ${PROJECT_BINARY_DIR}/${GAME_SHORT_NAME}/data
  )

  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ".")
  include(InstallRequiredSystemLibraries)

  if(PLATFORM_OSX)
    install(TARGETS ${EXE_TARGET}
      BUNDLE DESTINATION .
      RUNTIME DESTINATION .
    )
    install(DIRECTORY "${GAME_PROJECT_DIRECTORY}/data"
      DESTINATION "${EXE_TARGET}.app/Contents/Resources")
    install(FILES "${GAME_PROJECT_DIRECTORY}/icons/osx/app.icns"
      DESTINATION "${EXE_TARGET}.app/Contents/Resources")
    install(FILES "/usr/local/lib/libMoltenVK.dylib"
      DESTINATION "${EXE_TARGET}.app/Contents/Frameworks")
    install(FILES "${PROJECT_SOURCE_DIR}/platform/osx/MoltenVK_icd.json"
      DESTINATION "${EXE_TARGET}.app/Contents/Resources/vulkan/icd.d")

    install(CODE "
      include(BundleUtilities)
      fixup_bundle(\"${CMAKE_INSTALL_PREFIX}/${EXE_TARGET}.app\" \"${CMAKE_INSTALL_PREFIX}/${EXE_TARGET}.app/Contents/Frameworks/libMoltenVK.dylib\" \"\")
      " COMPONENT Runtime)

    install(CODE "execute_process(COMMAND codesign --deep --force --sign - ${CMAKE_INSTALL_PREFIX}/${EXE_TARGET}.app)")
  else()
    install(TARGETS ${EXE_TARGET} DESTINATION ".")
    install(DIRECTORY "${GAME_PROJECT_DIRECTORY}/data" DESTINATION ".")
  endif()

  set(CPACK_PACKAGE_NAME "${GAME_DISPLAY_NAME}")
  set(CPACK_PACKAGE_VENDOR "Freehold Apps Ltd")
  set(CPACK_PACKAGE_VERSION_MAJOR ${GAME_VERSION_MAJOR})
  set(CPACK_PACKAGE_VERSION_MINOR ${GAME_VERSION_MINOR})
  set(CPACK_PACKAGE_VERSION_PATCH 0)
  include(CPack)

  if(NOT CROSS_COMPILE)
    if(PLATFORM_LINUX OR PLATFORM_OSX OR PLATFORM_WINDOWS)
      add_subdirectory("tools")
      add_subdirectory("test")
    endif()
  endif()
endif()

if(TARGET shader_compiler)
  set(SHADER_DIR "${PROJECT_SOURCE_DIR}/core/src/vulkan/shaders")
  file(GLOB_RECURSE SHADER_SRCS "${SHADER_DIR}/*.glsl")
  set(SHADER_OUT_DIR "${GAME_PROJECT_DIRECTORY}/data/shaders")
  set(SHADER_STAMP "${SHADER_OUT_DIR}/.shaders_generated.stamp")

  add_custom_command(
    OUTPUT "${SHADER_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SHADER_OUT_DIR}"
    COMMAND "$<TARGET_FILE:shader_compiler>" "${SHADER_DIR}" "${GAME_PROJECT_DIRECTORY}/data/shaders.xml" "${SHADER_OUT_DIR}"
    COMMAND ${CMAKE_COMMAND} -E touch "${SHADER_STAMP}"
    DEPENDS ${SHADER_SRCS} "${GAME_PROJECT_DIRECTORY}/data/shaders.xml"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Running shader_compiler to produce SPV files..."
  )

  add_custom_target(generate_game_shaders ALL
    DEPENDS "${SHADER_STAMP}"
  )

  set(SHADER_OUT_DIR "${GAME_PROJECT_DIRECTORY}/editor/cache/shaders")
  set(SHADER_STAMP "${SHADER_OUT_DIR}/.shaders_generated.stamp")

  add_custom_command(
    OUTPUT "${SHADER_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SHADER_OUT_DIR}"
    COMMAND "$<TARGET_FILE:shader_compiler>" "${SHADER_DIR}" "${GAME_PROJECT_DIRECTORY}/data/shaders.xml" "${SHADER_OUT_DIR}" "--editor"
    COMMAND ${CMAKE_COMMAND} -E touch "${SHADER_STAMP}"
    DEPENDS ${SHADER_SRCS} "${GAME_PROJECT_DIRECTORY}/data/shaders.xml"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Running shader_compiler to produce SPV files..."
  )

  add_custom_target(generate_editor_shaders ALL
    DEPENDS "${SHADER_STAMP}"
  )
endif()
