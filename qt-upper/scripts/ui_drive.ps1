# ui_drive.ps1 —— 用 UI Automation 操作上位机控件（验证交互链路）
# 说明：坐标点击不可靠（前台窗口抢焦点），UIA 直接调用控件模式更稳。
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes

$AE = [System.Windows.Automation.AutomationElement]
$TS = [System.Windows.Automation.TreeScope]

$win = $AE::RootElement.FindFirst(
    $TS::Children,
    (New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, '边缘网关上位机 v1.0')))
if (-not $win) { Write-Output '没找到窗口'; exit 1 }

# 枚举所有后代控件，按类型+名字找目标
$nodes = $win.FindAll($TS::Descendants, [System.Windows.Automation.Condition]::TrueCondition)

$slider = $null
$sendBtn = $null
$stopBtn = $null
$historyBtn = $null

for ($i = 0; $i -lt $nodes.Count; $i++) {
    $n = $nodes.Item($i)
    $type = $n.Current.ControlType.ProgrammaticName
    $name = $n.Current.Name
    if ($type -eq 'ControlType.Slider' -and $name -eq '控制') { $slider = $n }
    if ($type -eq 'ControlType.Button' -and $name -eq '下发') { $sendBtn = $n }
    if ($type -eq 'ControlType.Button' -and $name -eq '喇叭停') { $stopBtn = $n }
    if ($type -eq 'ControlType.Button' -and $name -eq '查询历史') { $historyBtn = $n }
}

# 1) 设置滑块到 120 度
if ($slider) {
    $rvp = $slider.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    $rvp.SetValue(120)
    Start-Sleep -Milliseconds 300
    Write-Output ("滑块已设为 {0}" -f $rvp.Current.Value)
} else {
    Write-Output '未找到滑块'
}

# 2) 点击「下发」
if ($sendBtn) {
    $sendBtn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Write-Output '已点击「下发」'
} else {
    Write-Output '未找到「下发」按钮'
}

Start-Sleep -Seconds 2

# 3) 点击「喇叭停」
if ($stopBtn) {
    $stopBtn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Write-Output '已点击「喇叭停」'
} else {
    Write-Output '未找到「喇叭停」按钮'
}

Start-Sleep -Seconds 2

# 4) 点击「查询历史」
if ($historyBtn) {
    $historyBtn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Write-Output '已点击「查询历史」'
} else {
    Write-Output '未找到「查询历史」按钮'
}

Start-Sleep -Seconds 2

# 5) 读取状态栏（看是否出现"已下发"/"历史数据已加载"）
for ($i = 0; $i -lt $nodes.Count; $i++) {
    $n = $nodes.Item($i)
    if ($n.Current.ControlType.ProgrammaticName -eq 'ControlType.StatusBar') {
        Write-Output ("状态栏: " + $n.Current.Name)
    }
}
Write-Output '完成'
