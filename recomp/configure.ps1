param([ValidateSet('x86_64','arm64-v8a','armeabi-v7a')][string]$Abi='x86_64',
    [switch]$TrainPgo,
    [string]$PgoProfile='', [string]$OutputName=''
)
$ErrorActionPreference="Stop"
$PSNativeCommandUseErrorActionPreference=$true
if (($TrainPgo -or $PgoProfile) -and $Abi -notin @('arm64-v8a','armeabi-v7a')) {
    throw "Android PGO requires a static ARM build."
}
if ($TrainPgo -and $PgoProfile) { throw "Use either -TrainPgo or -PgoProfile." }
if ($PgoProfile) { $PgoProfile=(Resolve-Path -LiteralPath $PgoProfile).Path.Replace('\','/') }
$train = if ($TrainPgo) { 'ON' } else { 'OFF' }
Push-Location "$PSScriptRoot/.."
try {
$root=(Resolve-Path build/recomp).Path.Replace('\','/')
$hostdir="$root/host"
$runner="$hostdir/nds/runner"
$ndk="$env:ANDROID_HOME/ndk/29.0.14206865"

$output=if ($OutputName) { "$root/$OutputName" } else { "$root/$abi" }
$banks="$hostdir/title-banks"
cmake -G Ninja -S $runner -B $output "-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake" "-DANDROID_ABI=$abi" -DANDROID_PLATFORM=android-29 -DCMAKE_BUILD_TYPE=Release -DNDS_BUILD_PROFILE=release "-DNDS_FUNCTION_NATIVE_DIR=$hostdir/functions" -DNDS_ACCELERATED_RENDERER=COMPUTE -DNDS_BOOTSTRAP_FIRMWARE=ON -DNDS_ENABLE_COMPUTE_RENDERER=OFF -DNDS_SDL_BACKEND=NONE -DNDSRECOMP_COMPILE_JOBS=3 -DNDSRECOMP_COMPILER_CACHE=OFF "-DCMAKE_POLICY_VERSION_MINIMUM=3.5" "-DCMAKE_C_FLAGS_RELEASE=-O1 -DNDEBUG" "-DNDSRECOMP_TOMLPP_HEADER=$root/deps/toml.hpp" "-DNDS_RECOMP_UI_ROOT=$hostdir/ui" "-DNDS_TITLE_BANK_DIR=$banks" "-DRUSH_ANDROID_PGO_TRAIN=$train" "-DRUSH_ANDROID_PGO_PROFILE=$PgoProfile" -DNDS_TITLE_ROM_SHA1=bc617530bb9b6e4179f2e54d7816c38676812dde -DNDS_TITLE_VERSION=rush05-recomp


} finally { Pop-Location }
