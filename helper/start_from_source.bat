@echo off
rem Run the helper from source with a visible log (for development / troubleshooting).
rem First time:  py -m pip install -r requirements.txt
cd /d "%~dp0"
python claude_deck.py --console
pause
