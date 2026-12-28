@echo off
d:
cd \lab1992
echo === LAB1992: COMPILING ALL 12 CUSTOM WIN16 C 6.0 APPS === > c:\logs\lab1992.log
masm5 -w2 -Mx -t callvxd.asm,callvxd.obj; < nul >> c:\logs\lab1992.log
cl -c -G2sw -W3 -AM -Oas -Zp spypro.c < nul >> c:\logs\lab1992.log
link /NOD /AL:16 spypro.obj callvxd.obj, spypro.exe, spypro.map, libw mlibcew toolhelp, spypro.def; < nul >> c:\logs\lab1992.log
rc -31 spypro.exe < nul >> c:\logs\lab1992.log
if exist spypro.exe copy spypro.exe \win31\build\nodebug\ >> c:\logs\lab1992.log
for %%a in (cube3d plasma timetrvl neinspec wasm16 iconed asm16 crtshade play92 gpftest fontdual) do call buildone %%a
echo === LAB1992 DONE === >> c:\logs\lab1992.log
dir *.exe >> c:\logs\lab1992.log
