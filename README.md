Lithic3D
========

C++/Vulkan game engine supporting Windows, Linux, Mac, iPhone, and Android.


The current state of Lithic3D
-----------------------------

Lithic3D is still in early development and its API is in constant flux. I wouldn't yet recommend using it in any serious capacity. Its existence is mainly to serve the needs of the (Morrowind inspired) game I am currently working on. If and when I think Lithic3D is ready for others to use I'll bump the version number to 1.0.


License
-------

Currently, Lithic3D is licensed under version 3 of the GNU General Public License. If you'd like to use Lithic3D with a less restrictive license, get in touch and we can negotiate something.


Building from source
--------------------

You build the engine and your game at the same time with a single build command, for example:

```
    # Build the engine and your game project
    LITHIC3D_PROJECT=../game cmake --workflow --preset=linux-debug

    # Run your game
    cd ./build/linux/debug/engine/game
    ./game
```

where ../game is the path to your game project.

In Windows Powershell, the way you set the environment variable is slightly different, so the equivalent commands would be

```
    $env:LITHIC3D_PROJECT="..\game"; cmake --workflow --preset=windows-debug

    cd .\build\windows\debug\engine\game
    .\Debug\game.exe
```

To start a new project, copy and modify one of the examples.

### Prerequisites

#### Linux

* cmake
* vcpkg
* Vulkan SDK

Alteratively, use the supplied build environment, which will mount lithic3d at /lithic3d and your game project at /game.

```
    ./start_linux_env.sh relative_project_path
```

#### OS X and iOS

* XCode
* cmake
* vcpkg
* Vulkan SDK
* homebrew

#### Windows

* Visual Studio 17 2022
* cmake
* vcpkg
* Vulkan SDK

Make sure everything you need is on your PATH, including objdump.exe, which should be installed with Visual Studio. You can find the location of objdump by opening a Native Tools command prompt and typing `where objdump`.

#### Android

Linux host with the same prerequisites as above, plus

* Android Studio
* Android NDK (can be installed through Android Studio)

Make sure environment variables ANDROID_HOME and ANDROID_NDK_HOME are set.

#### Raspberry Pi 5

Lithic3D runs on Raspberry Pi 5 running Rasperry Pi OS Lite.

Obtain an aarch64 version of the Vulkan SDK and place at pi5/vulkan.

Use the `start_pi5_env.sh` script to create and enter the build environment, then build the application as usual.

### Build

To build, just run the relevant workflow from the project root, specifying your project location in the environment variable LITHIC3D_PROJECT.

To see the list of workflows

```
    cmake --workflow --list-presets
```

For example, to make a debug build on linux

```
    LITHIC3D_PROJECT=../game cmake --workflow --preset=linux-debug
```

You can also run the configure/build steps separately

```
    cmake --preset=linux-debug
    cmake --build --preset=linux-debug
```

See below for additional platform-specific instructions.

#### Linux

If you used the supplied build environment, be aware that the symlink to your game's data directory will point to a location inside the container, so you'll need to remake it, e.g. on the host, run

```
    rm lithic3d/build/linux/debug/engine/GAME/data
    ln -s GAME_DIR/data lithic3d/build/linux/debug/engine/GAME/data
```

#### Android

The build output is an AAB bundle located under build/android/gradle_output/GAME/outputs/bundle, which can be installed using the [bundle tool](https://github.com/google/bundletool/releases).

Convert the bundle to APKs

```
    java -jar ~/Downloads/bundletool-all-1.18.1.jar build-apks --bundle=./app-debug.aab --output=output.apks --local-testing
```

Install the APKs

```
    java -jar ~/Downloads/bundletool-all-1.18.1.jar install-apks --apks=output.apks
```

Before uploading to the Play Store, sign the bundle

```
    jarsigner -verbose -sigalg SHA256withRSA -digestalg SHA-256 -keystore ~/path/to/upload-keystore.jks app-release.aab upload
```

To generate the keys, run

```
    keytool -genkeypair -v -keystore upload-keystore.jks -alias upload -keyalg RSA -keysize 4096 -validity 20000
```

#### OS X

Build icon set for OSX

```
    brew install imagemagick

    cd ./engine/platform/osx
    ./build_icon_set.sh ./path/to/icon.png ./destination/directory
```

You should put the icon set in $LITHIC3D_PROJECT/icons/osx.

After running the osx-release preset, create an .app bundle with

```
    cmake --install ./build/osx/release
```

#### iOS

If Vulkan isn't found, source the setup-env.sh file before building for iOS

```
    . ~/VulkanSDK/1.3.280.1/iOS/setup-env.sh
```

If you get an error message complaining about missing provisioning profiles, make sure you've set up your provisioning profiles and set GAME_APPLE_TEAM_ID and GAME_BUNDLE_IDENTIFIER correctly in game.cmake.

To install on the device

```
    xcrun devicectl device install app --device <id> ./build/ios/debug/engine/Debug-iphoneos/game.app
```

You can obtain the device ID with

```
    xcrun devicectl list devices
```

To publish to the App Store

```
    xcodebuild -project ./build/ios/release/engine/Lithic3D.xcodeproj -scheme ALL_BUILD -configuration Release -sdk iphoneos -archivePath ./build/ios/game.xcarchive clean archive

    xcodebuild -exportArchive -archivePath ./build/ios/game.xcarchive -exportPath ./build/ios/export -exportOptionsPlist ./engine/platform/ios/ExportOptions.plist -allowProvisioningUpdates
```

Then use the Transporter app to perform the upload.

#### Raspberry Pi 5

Use the supplied build environment, then build as usual.

For example:

```
    ./start_pi5_env.sh ../relative/path/to/app
```

And once inside the build environment

```
    cd /lithic3d
    LITHIC3D_PROJECT=../game cmake --workflow --preset=pi5-release
```

The build will then be available inside the build directory on the host side.

### Debug

#### Android

See [Android Debugging](docs/android_debugging.md).

#### Raspberry Pi 5

On the device, start gdbserver

```
    gdbserver localhost:4444 ./your_game
```

Then, on the host, you can either use gdb-multiarch

```
    gdb-multiarch ./your_game

    # From within gdb
    target remote 192.168.XXX.XXX:4444

    # Set breakpoints, e.g.
    catch throw
    break game.cpp:321

    continue
```

Or ssh into the device and use its gdb client

```
    ssh username@192.168.XXX.XXX
    gdb ./your_game

    target remote localhost:4444

    # Proceed as above
```


Example projects
----------------

A number of example projects are provided that demonstrate how to use the various features of Lithic3D. The easiest way to start a new project is to copy and modify one of them.

To build one of the example projects such as 1_cube on linux

```
    LITHIC3D_PROJECT=./examples/1_cube cmake --workflow --preset=linux-debug
```


Games made with Lithic3D
------------------------

* [Minefield](https://freeholdapps.com/minefield)
