@echo off
REM Valida os patterns contra o CS2 instalado. Rodar DEPOIS de todo update do
REM jogo, ANTES de injetar — descobre assinatura quebrada em 2 s em vez de por
REM crash ou por feature morrendo calada.
REM
REM Instalacao em outro lugar:  set CS2_DIR=D:\...\Counter-Strike Global Offensive
python "%~dp0check_patterns.py" %*
