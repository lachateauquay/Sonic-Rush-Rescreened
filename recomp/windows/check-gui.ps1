# Run with Windows PowerShell -STA after pack.py. No downloads or user cache.
param([Parameter(Mandatory=$true)][string]$Rom)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
$testRoot = Join-Path $env:TEMP ('Rush test ' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory(
    (Resolve-Path build/recomp/portable/Sonic-Rush-Rescreened-Windows.zip).Path, $testRoot)
$folder = Join-Path $testRoot 'Sonic Rush Rescreened'
$exe = Join-Path $folder 'RushBuilder.exe'
$type = [Reflection.Assembly]::Load([IO.File]::ReadAllBytes($exe)).GetType('Launcher')
$type.GetField('Home','Static,NonPublic').SetValue($null,$folder)
$copy = Join-Path $folder 'renamed.NDS'
Copy-Item -LiteralPath $Rom -Destination $copy
[IO.File]::WriteAllText((Join-Path $folder 'a.nds'), 'invalid')
$before = [IO.DriveInfo]::GetDrives().Name -join ','
[Windows.Forms.Application]::EnableVisualStyles()
$form = [Activator]::CreateInstance($type,$true)
function Get-LauncherField($name) {
    $type.GetField($name,'Instance,NonPublic').GetValue($form)
}
function Test-LauncherBuild($file, $expected) {
    (Get-LauncherField rom).Text = $file
    (Get-LauncherField build).Enabled = $true
    (Get-LauncherField build).PerformClick()
    $phase = Get-LauncherField phase
    $label = if ((Get-LauncherField target).SelectedIndex -eq 1) { 'Building Windows ZIP' } else { 'Building Android Apk' }
    if ($phase.Text -cne $label -or !$phase.Visible -or $phase.Top -lt (Get-LauncherField progress).Bottom -or
        (Get-LauncherField target).Enabled) { throw 'Incorrect build progress or unlocked target' }
    while (Get-LauncherField busy) {
        [Windows.Forms.Application]::DoEvents()
        Start-Sleep -Milliseconds 25
    }
    $result = (Get-LauncherField status).Text
    if ($result -notlike $expected -or (Get-LauncherField folder).Visible) {
        throw "Unexpected result $result"
    }
    Write-Output $result
}
$timer = New-Object Windows.Forms.Timer
$timer.Interval = 100
$timer.add_Tick({
    $active = $form.OwnedForms | Select-Object -First 1
    if ($active -and $active.Owner -eq $form -and $active.Text -eq 'Android SDK agreement') {
        $timer.Stop()
        $active.CancelButton.PerformClick()
    }
})
try {
    $form.Show()
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    while (!(Get-LauncherField build).Enabled -and [DateTime]::UtcNow -lt $deadline) {
        [Windows.Forms.Application]::DoEvents()
        Start-Sleep -Milliseconds 25
    }
    if ((Get-LauncherField rom).Text -ne $copy) { throw 'ROM auto-selection failed' }
    Write-Output 'Auto-selected renamed ROM'
    foreach ($index in 0,1,2,3) {
        (Get-LauncherField target).SelectedIndex = $index
        if ((Get-LauncherField build).Text -ne @('Build APK','Build ZIP','Build both','Build APK')[$index]) { throw 'Incorrect build button' }
        Test-LauncherBuild $exe 'Select an unmodified*'
    }
    $timer.Start()
    Test-LauncherBuild (Resolve-Path -LiteralPath $Rom).Path 'Cancelled before downloading tools.'
    if ($timer.Enabled -or (Get-ChildItem -LiteralPath $folder -Directory | Where-Object Name -ne 'cache') -or
        (Test-Path "$folder/cache/*") -or $before -ne ([IO.DriveInfo]::GetDrives().Name -join ',')) {
        throw 'Expected cancellation before download'
    }
} finally {
    $timer.Dispose()
    $form.Dispose()
    if ((Split-Path $testRoot -Parent) -eq $env:TEMP -and (Split-Path $testRoot -Leaf) -match '^Rush test [a-f0-9]{32}$') {
        Remove-Item -LiteralPath $testRoot -Recurse -Force
    }
}
