# Builds the mod and installs it into the game.
#   -NoInstall  only build: several copies of the project share one game
#   -Autotest   include the harness that runs the bot from a file (src/autotest.cpp)
#   -Test       build and run the unit tests instead; they need neither the game nor Geode
param([switch]$Fresh, [switch]$NoInstall, [switch]$Autotest, [switch]$Test)

$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$env:Path = "$installer;" + [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" +
    [Environment]::GetEnvironmentVariable("Path", "User")
$vs = & vswhere.exe -latest -products * -property installationPath
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null
foreach ($name in "GEODE_SDK", "CPM_SOURCE_CACHE", "GEODE_BINDINGS_REPO_PATH") {
    Set-Item "env:$name" ([Environment]::GetEnvironmentVariable($name, "User"))
}
$clang = "C:/Program Files/LLVM/bin/clang-cl.exe"

$source = if ($Test) { "$PSScriptRoot\tests" } else { $PSScriptRoot }
$build = if ($Test) { "$PSScriptRoot\build\tests" } else { "$PSScriptRoot\build" }
$configure = @("-S", $source, "-B", $build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
    "-DCMAKE_C_COMPILER=$clang", "-DCMAKE_CXX_COMPILER=$clang")
if (-not $Test) {
    $configure += "-DFMT_MODULE=OFF", "-DGEODE_DONT_INSTALL_MODS=$(if ($NoInstall) { 'ON' } else { 'OFF' })",
        "-DGMODE_AUTOTEST=$(if ($Autotest) { 'ON' } else { 'OFF' })"
}
if ($Fresh) { $configure += "--fresh" }
cmake @configure
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE -or -not $Test) { exit $LASTEXITCODE }
& "$build\gmode_tests.exe"
exit $LASTEXITCODE
