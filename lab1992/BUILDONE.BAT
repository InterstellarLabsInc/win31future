@echo off
echo --- %1 --- >> c:\logs\stage23.log
cl -c -G2sw -W3 -AM -Oas -Zp %1.c < nul >> c:\logs\stage23.log
link /NOD /AL:16 %1.obj, %1.exe, %1.map, libw mlibcew toolhelp mmsystem shell, %1.def; < nul >> c:\logs\stage23.log
rc -31 %1.exe < nul >> c:\logs\stage23.log
if exist %1.exe copy %1.exe \win31\build\nodebug\ >> c:\logs\stage23.log
