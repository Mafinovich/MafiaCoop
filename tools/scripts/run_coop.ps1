# Starts a host and, 8 s later, a client from the dev game folder (two windows on one PC)
$game = Join-Path $PSScriptRoot "..\..\MafiaDev"
Start-Process -FilePath (Join-Path $game "Game.exe") -WorkingDirectory $game -ArgumentList "-coop host -nick mafinovich"
Start-Sleep -Seconds 8
Start-Process -FilePath (Join-Path $game "Game.exe") -WorkingDirectory $game -ArgumentList "-coop client -connect 127.0.0.1 -nick Player2"
