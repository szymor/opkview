# try-viewer.ps1 OPKVIEW PACKAGE: opens the package, looks at the title and closes the window
param([string]$Viewer, [string]$Package)
$ErrorActionPreference = 'Stop'
$p = Start-Process (Resolve-Path $Viewer) -ArgumentList "`"$(Resolve-Path $Package)`"" -PassThru
$want = "$(Split-Path -Leaf $Package) - Tiny OPK Viewer"
for ($i = 0; $i -lt 60 -and -not $p.HasExited -and $p.MainWindowTitle -ne $want; $i++) {
	Start-Sleep -Milliseconds 500
	$p.Refresh()
}
if ($p.HasExited) { throw "opkview stopped with $($p.ExitCode)" }
if ($p.MainWindowTitle -ne $want) { $p.Kill(); throw "the title is '$($p.MainWindowTitle)', not '$want'" }
$null = $p.CloseMainWindow()
if (-not $p.WaitForExit(10000)) { $p.Kill(); throw 'opkview did not close' }
if ($p.ExitCode -ne 0) { throw "opkview ended with $($p.ExitCode)" }
"opened $Package"
