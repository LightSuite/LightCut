# Recorre LightCut con UI Automation: nombres, tipos, patrones y foco. Uso: uia.ps1 exe video
param($Exe, $Video)
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$A = [Windows.Automation.AutomationElement]
$p = Start-Process $Exe -ArgumentList "`"$Video`"" -PassThru
try {
    $w = $null
    for ($i = 0; $i -lt 100 -and -not $w; $i++) {
        Start-Sleep -Milliseconds 50
        $w = $A::RootElement.FindFirst('Children', (New-Object Windows.Automation.PropertyCondition($A::ProcessIdProperty, $p.Id)))
    }
    Start-Sleep -Milliseconds 800
    $all = $w.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
    foreach ($e in $all) {
        $c = $e.Current
        $pat = ($e.GetSupportedPatterns() | ForEach-Object { $_.ProgrammaticName -replace 'PatternIdentifiers.Pattern', '' }) -join ','
        '{0,-12} {1,-60} on={2} foco={3} [{4}] {5}' -f ($c.ControlType.ProgrammaticName -replace 'ControlType.', ''), $c.Name, $c.IsEnabled, $c.IsKeyboardFocusable, $pat, $c.BoundingRectangle
    }
    $fail = 0
    function Find($type, $pattern) { $all | Where-Object { $_.Current.ControlType -eq $type -and ($_.GetSupportedPatterns() -contains $pattern) } }
    $sliders = @(Find ([Windows.Automation.ControlType]::Slider) ([Windows.Automation.RangeValuePattern]::Pattern))
    if ($sliders.Count -ne 2) { 'FALLA: no hay dos manijas'; $fail++ }
    else {
        $r = $sliders[0].GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        $r.SetValue(3.0); Start-Sleep -Milliseconds 200
        "manija de inicio tras SetValue(3): $($r.Current.Value) entre $($r.Current.Minimum) y $($r.Current.Maximum)"
        if ([math]::Abs($r.Current.Value - 3) -gt 0.05) { 'FALLA: no se movio'; $fail++ }
        # Con una parte marcada aparece la barra que la mueve entera
        $all = $w.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
        $s = @(Find ([Windows.Automation.ControlType]::Slider) ([Windows.Automation.RangeValuePattern]::Pattern))
        if ($s.Count -ne 3) { 'FALLA: no aparecio la barra'; $fail++ }
        else {
            $v = $s | ForEach-Object { $_.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern) }
            $len = $v[1].Current.Value - $v[0].Current.Value
            $v[2].SetValue(1.0); Start-Sleep -Milliseconds 200
            "barra tras SetValue(1): '$($s[2].Current.Name)'"
            if ([math]::Abs($v[0].Current.Value - 1) -gt 0.05 -or [math]::Abs($v[1].Current.Value - $v[0].Current.Value - $len) -gt 0.05) { 'FALLA: la barra no conservo la duracion'; $fail++ }
        }
    }
    $checks = @($all | Where-Object { $_.Current.ControlType -eq [Windows.Automation.ControlType]::CheckBox })
    $t = $checks[0].GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
    $before = $t.Current.ToggleState; $t.Toggle(); Start-Sleep -Milliseconds 200
    "casilla '$($checks[0].Current.Name)': $before -> $($t.Current.ToggleState)"
    if ($before -eq $t.Current.ToggleState) { 'FALLA: la casilla no cambio'; $fail++ }
    $t.Toggle()
    if (@($all | Where-Object { $_.Current.IsKeyboardFocusable -and -not $_.Current.Name }).Count) { 'FALLA: hay controles sin nombre'; $fail++ }
    $(if ($fail) { 'UIA_FAIL' } else { 'UIA_OK' })
} finally { if (-not $p.HasExited) { [void]$p.CloseMainWindow(); if (-not $p.WaitForExit(5000)) { 'no cerro'; $p.Kill() } } }
