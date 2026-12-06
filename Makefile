all:
	powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target All

core:
	powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Core

snip:
	powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Snip

photos:
	powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Photos

clean:
	powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Clean
