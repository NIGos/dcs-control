@echo off
rem The pilot's stop of a background flight: DCS is asked to leave, after 15 seconds it is ended. No further background flight starts until the file is deleted.
echo stopped by the pilot %date% %time%> "E:\Storage\Code Projects\DCSControl\artifacts\.lane\background-stop.flag"
echo DCS closes now (15 seconds at most). This window may be closed.
timeout /t 5 >nul
