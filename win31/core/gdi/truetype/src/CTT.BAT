@echo off
cl -c -W3 -G2sr -Zepi -Oaxsz -I..\h -DPC_OS -FaW\%1.as1 -NT%2 -DWINDOWS -DIN_ASM %1.c >> c:\logs\stage8.log
sed -f data_seg.sed W\%1.as1 >W\%1.asm
masm -I..\inc -W2 W\%1.asm,W\%1.obj; >> c:\logs\stage8.log
del W\%1.as?
