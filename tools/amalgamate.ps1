param()

$ErrorActionPreference = 'Stop'
$exportRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$templatePath = Join-Path $exportRoot 'internal\miraOCR_modular.inc'
$outputPath = Join-Path $exportRoot 'miraOCR.cpp'

$content = Get-Content -LiteralPath $templatePath -Raw -Encoding UTF8
foreach ($module in @('linear_native', 'linear_photo', 'qr_negative_bound', 'qr_detect', 'qr_decode', 'frame_prediction', 'parallel_decoder')) {
    $modulePath = Join-Path $exportRoot ("internal\$module.hpp")
    $source = Get-Content -LiteralPath $modulePath -Raw -Encoding UTF8
    $source = [regex]::Replace($source, '(?m)^#pragma once[ \t]*\r?\n', '')
    if ($module -eq 'qr_detect') {
        $source = [regex]::Replace($source, '(?m)^#include "qr_negative_bound\.hpp"[ \t]*\r?\n', '')
    }
    $needle = '#include "internal/' + $module + '.hpp"'
    if (-not $content.Contains($needle)) { throw "Include atteso assente: $needle" }
    $content = $content.Replace($needle, "// Modulo interno originale: $module`r`n" + $source)
}
if ($content -match 'vendor/|third_party/') { throw 'Riferimento a libreria terza nel sorgente generato' }
[System.IO.File]::WriteAllText($outputPath, $content, [System.Text.UTF8Encoding]::new($false))
Write-Output "Generato $outputPath (sorgente C++ autonomo)"
