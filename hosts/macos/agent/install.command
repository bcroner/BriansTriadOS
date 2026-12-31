#!/bin/bash
# Double-click inside the macOS guest to turn on clipboard sharing for this user.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bin="$HOME/Library/Application Support/BriansTriadOS"
plist="$HOME/Library/LaunchAgents/com.rznai.triados-agent.plist"
mkdir -p "$bin" "$HOME/Library/LaunchAgents"
launchctl bootout "gui/$UID/com.rznai.triados-agent" 2>/dev/null || true
cp "$here/triados-agent" "$bin/triados-agent"
xattr -c "$bin/triados-agent"
cat > "$plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>com.rznai.triados-agent</string>
  <key>ProgramArguments</key><array><string>$bin/triados-agent</string></array>
  <key>RunAtLoad</key><true/><key>KeepAlive</key><true/>
</dict></plist>
P
launchctl bootstrap "gui/$UID" "$plist"
echo "Clipboard sharing is on. You can close this window."
