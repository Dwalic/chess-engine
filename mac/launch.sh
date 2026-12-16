#!/bin/zsh
# Starts the chess app (if not already running) and opens it in the browser.
DIR="$HOME/Development/chess-engine/mac"
if ! curl -s -o /dev/null --max-time 1 http://127.0.0.1:8777/api/state; then
  cd "$DIR" && nohup ./venv/bin/python app.py --no-browser > /tmp/chessapp.log 2>&1 &
  for i in {1..40}; do curl -s -o /dev/null --max-time 1 http://127.0.0.1:8777/api/state && break; sleep 0.25; done
fi
open "http://127.0.0.1:8777/"
