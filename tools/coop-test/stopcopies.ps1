# Stop only the COOPA..COOPD test copies (matched by full path), nothing else.
$dir = if ($env:GE_COOP_TEST_DIR) { $env:GE_COOP_TEST_DIR } else { Join-Path $PSScriptRoot '..\..\..\mp-test' }
$dir = [System.IO.Path]::GetFullPath($dir)
$mine = @('A','B','C','D') | ForEach-Object { Join-Path $dir "COOP$_\GoldenEye 007.exe" }
Get-Process -Name 'GoldenEye 007' -ErrorAction SilentlyContinue | Where-Object { $mine -contains $_.Path } | ForEach-Object { Write-Host "stopping $($_.Id) $($_.Path)"; Stop-Process -Id $_.Id -Confirm:$false }
