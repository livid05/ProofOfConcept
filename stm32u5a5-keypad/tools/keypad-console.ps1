# Console for the v1 keyboard firmware. The keyboard also shows up as a
# "USB Serial Device (COMx)"; this finds that port by the keyboard's USB ID
# (0483:5710), shows every key event, and sends the keys you type:
# h help, k key table, t self-test, s status, r live raw, z re-zero,
# f forget travel, m learn wiring. Ctrl+C quits.
#
# If the board disappears (reset, crash, re-flash, loose cable) the console
# says when, waits for it to come back, and reconnects by itself. The board
# then prints its banner again, including why it last reset.
#
# The keypad keeps typing into whatever window has focus. In a VS Code task
# panel single keys cannot be read, so type a command letter and press Enter.
param([string]$Port = '')
$ErrorActionPreference = 'Stop'
$idPattern = 'VID_0483&PID_5710'
$fixedPort = $Port

function Find-Port {
    if ($fixedPort) { return $fixedPort }
    $dev = Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue |
        Where-Object { $_.PNPDeviceID -match $idPattern -and $_.Name -match '\((COM\d+)\)' } |
        Select-Object -First 1
    if ($dev -and $dev.Name -match '\((COM\d+)\)') { return $Matches[1] }
    return ''
}

function Open-Port {
    $shown = $false
    while ($true) {
        $p = Find-Port
        if ($p) {
            try {
                $s = New-Object System.IO.Ports.SerialPort $p, 115200
                $s.DtrEnable = $true   # tells the board a terminal is open: it prints its banner
                $s.RtsEnable = $true
                $s.ReadTimeout = 50
                $s.WriteTimeout = 200
                $s.Open()
                Write-Host "[$(Get-Date -Format HH:mm:ss)] connected on $p" -ForegroundColor Cyan
                return $s
            } catch {
                # The port can exist for a moment before Windows lets it be opened.
            }
        }
        if (!$shown) {
            Write-Host "[$(Get-Date -Format HH:mm:ss)] waiting for the keypad (USB $idPattern). Is v1 flashed, BOOT released and RST pressed?" -ForegroundColor Yellow
            $shown = $true
        }
        Start-Sleep -Milliseconds 500
    }
}

Write-Host 'Keypad console. Commands: h help, k keys, t self-test, s status, r raw, z re-zero, f forget travel, m learn wiring. Ctrl+C quits.' -ForegroundColor Cyan

# Typed input: single keys when the window supports it, otherwise whole lines
# read by a background thread (first character of each line is sent).
$lineQueue = New-Object System.Collections.Concurrent.ConcurrentQueue[string]
$lineReader = $null
$canType = $true
$sp = $null
try {
    while ($true) {
        if (!$sp -or !$sp.IsOpen) { $sp = Open-Port }
        try {
            if ($sp.BytesToRead -gt 0) { Write-Host -NoNewline $sp.ReadExisting() }
            if ($canType) {
                # Only the key reading is inside this try: a closed port must
                # not be mistaken for "this window cannot read keys".
                $keys = @()
                try {
                    while ([Console]::KeyAvailable) {
                        $k = [Console]::ReadKey($true)
                        if ($k.KeyChar -ne [char]0) { $keys += [string]$k.KeyChar }
                    }
                } catch [System.InvalidOperationException] {
                    $canType = $false
                    Write-Host '(This window cannot read single keys. Type a command letter and press Enter instead.)'
                    $lineReader = [powershell]::Create().AddScript({
                        param($q)
                        while ($true) {
                            $l = [Console]::In.ReadLine()
                            if ($null -eq $l) { break }
                            $q.Enqueue($l)
                        }
                    }).AddArgument($lineQueue)
                    [void]$lineReader.BeginInvoke()
                }
                foreach ($c in $keys) { $sp.Write($c) }
            }
            $typed = $null
            while ($lineQueue.TryDequeue([ref]$typed)) {
                if ($typed.Length -gt 0) { $sp.Write($typed.Substring(0, 1)) }
            }
        } catch {
            # Port gone: board reset, crashed, re-flashed or unplugged.
            Write-Host ''
            Write-Host "[$(Get-Date -Format HH:mm:ss)] keypad disconnected ($($_.Exception.Message.Trim())). Reconnecting..." -ForegroundColor Yellow
            try { $sp.Close() } catch { }
            $sp = $null
            Start-Sleep -Milliseconds 500
            continue
        }
        Start-Sleep -Milliseconds 15
    }
} finally {
    if ($lineReader) { $lineReader.Stop() }
    if ($sp -and $sp.IsOpen) { $sp.Close() }
}
