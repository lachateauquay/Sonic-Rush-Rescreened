param([string]$Rom="input.nds",
      [string]$Project="$PSScriptRoot/../rush05-review", [ValidateSet('x86_64','arm64-v8a','armeabi-v7a')][string]$Abi='x86_64')
$ErrorActionPreference="Stop"
$PSNativeCommandUseErrorActionPreference=$true
$Rom=(Resolve-Path -LiteralPath $Rom).Path
Push-Location "$PSScriptRoot/../build/recomp"
try {
$tools="$env:ANDROID_HOME/build-tools/35.0.0"
$jar="$env:ANDROID_HOME/platforms/android-35/android.jar"
New-Item -Force -ItemType Directory assets | Out-Null
Copy-Item "$Project/config/game.toml" assets/game.toml -Force
New-Item -Force -ItemType Directory lib/$Abi | Out-Null
if ((Get-FileHash $Rom -Algorithm SHA1).Hash -ne "bc617530bb9b6e4179f2e54d7816c38676812dde") {throw "Expected USA dump"}
# Only the locally built game contains the verified cartridge image.
Copy-Item $Rom assets/game.nds -Force
python "$PSScriptRoot/viewport_art.py" $Rom assets/viewport-art.bin --lcd-font assets/lcd-font.bin
& "$env:ANDROID_HOME/ndk/29.0.14206865/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe" -o lib/$Abi/libnds_runner.so $Abi/libnds_runner.so
# Isolate each compile so removed and renamed classes cannot leak into DEX.
$classRoot = (Get-Location).Path
$classes = New-Item -ItemType Directory -Path (Join-Path $classRoot ("javac-" + [guid]::NewGuid()))
try {
    $sources = (Get-ChildItem -LiteralPath $PSScriptRoot -File -Filter '*.java' | Sort-Object Name).FullName
    javac -encoding UTF-8 -source 8 -target 8 -classpath $jar -d $classes.FullName @sources
    jar cf code.jar -C $classes.FullName .
} finally {
    # Only clean up the freshly created compiler output under build/recomp.
    if ($classes.Parent.FullName -eq $classRoot -and $classes.Name -like 'javac-*') {
        $classes.Delete($true)
    }
}
& "$tools/d8.bat" --lib $jar --min-api 29 --output . code.jar
New-Item -Force -ItemType Directory res/drawable-nodpi | Out-Null
python "$PSScriptRoot/banner_icon.py" $Rom res/drawable-nodpi/ds_icon.png
& "$tools/aapt2.exe" compile --dir res -o icon-res.zip
python "$PSScriptRoot/touch_art.py" touch-res/drawable-nodpi
& "$tools/aapt2.exe" compile --dir touch-res -o touch-res.zip
& "$tools/aapt2.exe" link --manifest "$PSScriptRoot/AndroidManifest.xml" -I $jar  --version-code 903 --version-name 0.9.3-beta -o raw.apk icon-res.zip touch-res.zip
jar uf raw.apk assets/game.nds assets/game.toml assets/viewport-art.bin assets/lcd-font.bin classes.dex lib/$Abi/libnds_runner.so
& "$tools/zipalign.exe" -f -P 16 4 raw.apk aligned.apk
if (!(Test-Path "KEEP FOR UPDATES.jks")) {
    keytool -genkeypair -keystore "KEEP FOR UPDATES.jks" -storepass android -keypass android -alias debug -keyalg RSA -validity 3650 -dname "CN=Local Debug"
}
$apk="test.apk"
& "$tools/apksigner.bat" sign --ks "KEEP FOR UPDATES.jks" --ks-pass pass:android --out $apk aligned.apk

$entries = jar tf $apk
if (@($entries -ceq "assets/game.nds").Count -ne 1) { throw "Expected one bundled ROM" }
} finally { Pop-Location }
