<!-- GENERATED from spec/versions.json by tools/compat_table.py - do not edit by hand. -->

## Compatibility

Protocol version **2** (identifiers, layouts and magic payloads of `spec/can_protocol.json`).

| Project | Kind | Version | Shared code |
|---|---|---|---|
| Tool head firmware (`URTC`) | firmware | 0.5.3 (main firmware 0.5.3, main bootloader 0.5.5, slave firmware 0.3.3, slave bootloader 0.3.7) | 0.3.5 |
| Flasher (`URTC-FLASHER`) | program | 0.6.3 | 0.3.5 |
| Gateway in front of the bus (`URTC-GATEWAY`) | program | 0.1.3 | 0.3.5 |
| Tester (`URTC-TESTER`) | program | 0.6.2 | 0.3.5 |
| Web studio (`URTC-WEB-STUDIO`) | program | 0.5.6 | 0.3.5 |
| Updater (`URTC-UPDATER`) | program | 0.3.6 | 0.3.5 |
| Smart rack (`URTC-SMART-RACK`) | firmware | 0.3.0 | 0.2.6 |
| Vision tool (`URTC-VISION-TOOL`) | firmware | 0.2.4 | 0.2.6 |
| Documentation generator (`URTC-DOCS`) | program | 0.2.1 | - |
| Shared protocol and code (`URTC-COMMON`) | library | 0.3.5 | 0.3.5 |

Every project listed speaks the protocol version above; "Shared code" is the version of URTC-COMMON that the protocol code of the project is a checked copy of (its other copies, such as texts and dialogs, are refreshed on their own).
