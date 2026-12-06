@echo off
title Amphestamine
cd /d "%~dp0"
if not exist node_modules call npm install
:loop
echo [%date% %time%] iniciando bot
node src\index.js
echo [%date% %time%] Bot caiu (codigo %errorlevel%), reiniciando em 5s...
ping -n 6 127.0.0.1 >nul
goto loop
