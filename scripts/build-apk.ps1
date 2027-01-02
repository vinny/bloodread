# Builds the signed BloodRead Android APK (arm64-v8a) without Gradle.
# Requires: blood, ANDROID_HOME, ANDROID_NDK_HOME, javac, keytool.
# Copies the final APK to dist/bloodread.apk and cleans intermediate caches.
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path "$PSScriptRoot\..").Path
$Work = "$Root\build\apk"
$Dist = "$Root\dist"
$BloodSo = "$Root\build\libbloodread.so"

$Sdk = $env:ANDROID_HOME
if (-not $Sdk) { $Sdk = $env:ANDROID_SDK_ROOT }
if (-not $Sdk -or -not (Test-Path $Sdk)) {
    throw "ANDROID_HOME or ANDROID_SDK_ROOT must point to the Android SDK."
}

$Ndk = $env:ANDROID_NDK_HOME
if (-not $Ndk) { $Ndk = $env:ANDROID_NDK_ROOT }
if (-not $Ndk) { $Ndk = $env:NDK_HOME }
if (-not $Ndk -or -not (Test-Path $Ndk)) {
    throw "ANDROID_NDK_HOME must point to the Android NDK."
}

$BuildTools = Get-ChildItem "$Sdk\build-tools" -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $BuildTools) { throw "No build-tools found under $Sdk\build-tools." }
$Bt = $BuildTools.FullName

$Platform = Get-ChildItem "$Sdk\platforms" -Directory -Filter "android-*" | Sort-Object Name -Descending | Select-Object -First 1
if (-not $Platform) { throw "No platform found under $Sdk\platforms." }
$AndroidJar = "$($Platform.FullName)\android.jar"

$Strip = Get-ChildItem "$Ndk\toolchains\llvm\prebuilt" -Recurse -Filter "llvm-strip.exe" | Select-Object -First 1
if (-not $Strip) { throw "llvm-strip.exe not found under $Ndk." }

$SavedBloodCc = $env:BLOOD_CC
Remove-Item Env:BLOOD_CC -ErrorAction SilentlyContinue

try {
    New-Item -ItemType Directory -Force -Path "$Root\build", $Dist, "$Work\classes", "$Work\dex", "$Work\lib\arm64-v8a" | Out-Null

    Push-Location $Root
    try {
        & blood build bloodread_android.main --emit cdylib --target android-arm64 -o $BloodSo
        if ($LASTEXITCODE -ne 0) { throw "blood build failed with exit code $LASTEXITCODE" }
    } finally {
        Pop-Location
    }

    $SoPath = "$Work\lib\arm64-v8a\libbloodread.so"
    Copy-Item $BloodSo $SoPath -Force
    & $Strip.FullName --strip-unneeded $SoPath

    $JavaFiles = @()
    $JavaFiles += Get-ChildItem "$Root\android_app\android\java" -Recurse -Filter "*.java" | Select-Object -ExpandProperty FullName
    $JavaFiles += Get-ChildItem "$Root\native\java" -Recurse -Filter "*.java" | Select-Object -ExpandProperty FullName

    & javac -source 11 -target 11 -cp $AndroidJar -d "$Work\classes" @JavaFiles
    if ($LASTEXITCODE -ne 0) { throw "javac failed with exit code $LASTEXITCODE" }

    $ClassFiles = Get-ChildItem "$Work\classes" -Recurse -Filter "*.class" | Select-Object -ExpandProperty FullName
    & "$Bt\d8.bat" --min-api 28 --lib $AndroidJar --output "$Work\dex" @ClassFiles
    if ($LASTEXITCODE -ne 0) { throw "d8 failed with exit code $LASTEXITCODE" }

    & "$Bt\aapt2.exe" compile --dir "$Root\native\res" -o "$Work\res.zip"
    if ($LASTEXITCODE -ne 0) { throw "aapt2 compile failed with exit code $LASTEXITCODE" }

    & "$Bt\aapt2.exe" link -I $AndroidJar --manifest "$Root\native\AndroidManifest.xml" `
        --min-sdk-version 28 --target-sdk-version 35 `
        --version-code 8 --version-name 0.4.1 `
        "$Work\res.zip" `
        -o "$Work\unsigned.apk"
    if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed with exit code $LASTEXITCODE" }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $Zip = [System.IO.Compression.ZipFile]::Open("$Work\unsigned.apk", [System.IO.Compression.ZipArchiveMode]::Update)
    try {
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($Zip, "$Work\dex\classes.dex", "classes.dex", [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($Zip, $SoPath, "lib/arm64-v8a/libbloodread.so", [System.IO.Compression.CompressionLevel]::NoCompression) | Out-Null
    } finally {
        $Zip.Dispose()
    }

    & "$Bt\zipalign.exe" -f -p 4 "$Work\unsigned.apk" "$Work\aligned.apk"
    if ($LASTEXITCODE -ne 0) { throw "zipalign failed with exit code $LASTEXITCODE" }

    $Ks = "$env:USERPROFILE\.android\debug.keystore"
    if (-not (Test-Path $Ks)) {
        New-Item -ItemType Directory -Force -Path "$env:USERPROFILE\.android" | Out-Null
        & keytool -genkey -v -keystore $Ks -storepass android -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
        if ($LASTEXITCODE -ne 0) { throw "keytool failed with exit code $LASTEXITCODE" }
    }

    $FinalApk = "$Dist\bloodread.apk"
    & "$Bt\apksigner.bat" sign --ks $Ks --ks-pass pass:android --key-pass pass:android --out $FinalApk "$Work\aligned.apk"
    if ($LASTEXITCODE -ne 0) { throw "apksigner failed with exit code $LASTEXITCODE" }

    $Size = (Get-Item $FinalApk).Length
    $SoSize = (Get-Item $SoPath).Length
    Write-Output "Built $FinalApk ($Size bytes, libbloodread.so stripped: $SoSize bytes)"
} finally {
    if ($SavedBloodCc) {
        $env:BLOOD_CC = $SavedBloodCc
    }
    # Zero build cache left on disk after packaging.
    if (Test-Path "$Root\build") {
        Remove-Item "$Root\build" -Recurse -Force
    }
}
