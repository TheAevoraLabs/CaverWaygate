# RCSP v1

Probe trusted binaries with --capabilities-json. Require rcsp 1 and explicitMods true. Pass --assets, --data-dir, --save-dir and --cache-dir with absolute existing directories. Pass --strict-mods even for vanilla. Repeat --mod-path in initialization order for selected mod directories. Existing asset mount ordering is retained.

--rcsp-stdio-v1 enables inherited pipes. Commands are single bytes on stdin. Send ? for pong or Q for graceful shutdown. Read stdout continuously, ignoring lines without the RCSP/1 prefix. Events are hello, ready (frame loop entered), pong, stopped and failed. The process exit status is authoritative. stderr is the engine log. No public listener or command interpreter is used.
