# VanlynOkeY Android project

A branded Android Studio starter project using the supplied VanlynOkeY logo.

## Current working functionality
- Android app shell with VanlynOkeY branding and dark/neon styling.
- Requests permission to read audio stored on the device.
- Lists local music and plays selected tracks using Android MediaPlayer.
- Includes an online-feature placeholder; no online music catalogue or streaming API has been configured.

## Build on GitHub using a phone
1. Create a GitHub repository.
2. Upload the contents of this folder to the repository root (including `.github`).
3. Open Actions.
4. Select **Build VanlynOkeY APK** and tap **Run workflow**.
5. Download the `VanlynOkeY-debug-apk` artifact.

## About the recovered SongHub files
`recovered/songhubapp-decompiled-source.zip` is the complete decompiler output from the supplied APK. It is preserved as a reference, not automatically compiled into this starter app. Decompiled code is not the original Android Studio project: original Gradle files, exact dependency versions, source comments and some build configuration cannot be recovered reliably from an APK. Integration of the original SongHub screens, native libraries and service endpoints requires a separate compatibility pass.

## App identity
- Display name: VanlynOkeY
- Application ID: `com.vanlynokey.app`
- Version: 1.0.0

Only use recovered code, assets, audio, libraries, and online services that you own or are authorized to reuse. This starter does not include SongHub's original online service credentials or server access.
