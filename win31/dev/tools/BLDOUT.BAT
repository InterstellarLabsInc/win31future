@echo off
:TOP
if exist %1 del %1
shift
if "%1"=="" goto END
goto TOP
:END
