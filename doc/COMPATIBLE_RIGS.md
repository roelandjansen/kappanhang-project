# Compatible Rigs

The following ICOM transceivers have been tested and work with kappanhang:

| Rig      | CI-V Address |
|----------|-------------|
| IC-705   | 0xA4 |
| IC-7300 Mark II | 0x94 |
| IC-7610  | 0x98 |
| IC-7760  | 0x8C |
| IC-7851  | 0x8E |
| IC-905   | 0xAC |
| IC-9700  | 0xA2 |

## Notes

- CI-V address is auto-detected on connect; manual override available via `-c` flag
- All models require RS-BA1 network remote control capability; USB-only models (e.g. original IC-7300) are not supported
- Tuning steps 0-13 are standard ICOM (1 Hz – 100 kHz); steps 14-19 are extended
  and probed automatically — rigs that don't support them skip silently
- IC-9700 supports 1 MHz tuning step (index 16); useful for 23cm (1240–1300 MHz)
- IC-7300 Mark II cannot be auto-distinguished from the original IC-7300; use `--model 73002` for extended range validation
- Other ICOM rigs with RS-BA1 network support are expected to work
