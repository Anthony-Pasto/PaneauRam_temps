#!/usr/bin/env bash
set -eu

# Laisser SSH sous WSL gérer le terminal et utiliser Windows pour le réseau.
exec powershell.exe -NoLogo -NoProfile -NonInteractive -Command '
& {
    param([string]$adresse, [int]$port)
    $ErrorActionPreference = "Stop"
    $client = [Net.Sockets.TcpClient]::new($adresse, $port)
    try {
        $reseau = $client.GetStream()
        $envoi = [Console]::OpenStandardInput().CopyToAsync($reseau)
        $reception = $reseau.CopyToAsync([Console]::OpenStandardOutput())
        $fin = [Threading.Tasks.Task]::WhenAny($envoi, $reception).GetAwaiter().GetResult()
        if ($fin -eq $envoi) {
            [void]$envoi.GetAwaiter().GetResult()
            $client.Client.Shutdown([Net.Sockets.SocketShutdown]::Send)
        }
        [void]$reception.GetAwaiter().GetResult()
    } finally {
        $client.Dispose()
    }
}' "$1" "$2"
