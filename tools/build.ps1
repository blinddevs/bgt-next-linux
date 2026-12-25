param([ValidateSet('Debug','Release')][string]$Configuration='Release',[switch]$Test)
$ErrorActionPreference='Stop'
$workspace=Split-Path -Parent $PSScriptRoot
$locator='C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $locator)) { throw 'Visual Studio with C++ tools is required.' }
$installation=& $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $installation) { throw 'No Visual Studio C++ toolchain found.' }
$cmake=Join-Path $installation 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { throw 'Visual Studio CMake component is required.' }
$vsVersion=& $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion
$vsMajor=[int]($vsVersion.Split('.')[0])
$generator=if ($vsMajor -ge 18) { 'Visual Studio 18 2026' } elseif ($vsMajor -eq 17) { 'Visual Studio 17 2022' } else { throw 'Visual Studio 2022 or newer is required.' }
& $cmake -S $workspace -B (Join-Path $workspace 'build') -G $generator -A x64
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
& $cmake --build (Join-Path $workspace 'build') --config $Configuration --parallel 4
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
if ($Test) {
  & (Join-Path (Split-Path -Parent $cmake) 'ctest.exe') --test-dir (Join-Path $workspace 'build') -C $Configuration --output-on-failure
  if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
}
