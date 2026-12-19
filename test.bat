@echo off
rem Test minimal du BA63 : affiche LABBEJ27, sans ba63.exe.
rem Garder l'espace avant ">" : "7>" serait compris comme une redirection.
set PORT=COM2
mode %PORT%: BAUD=9600 PARITY=O DATA=8 STOP=1 RTS=ON DTR=ON
echo LABBEJ27 > %PORT%
pause
