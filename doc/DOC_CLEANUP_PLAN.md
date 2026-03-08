# Documentation Cleanup Plan

## Current State (doc/)

```
COMPATIBLE_RIGS.md              ✅ KEEP - lists supported radios
HOTKEYS.md                      ✅ KEEP - keyboard shortcuts reference
RTAUDIO_INTEGRATION.md          🔄 MERGE into main README
RTAUDIO_QUICKSTART.md           🔄 MERGE into main README  
RTAUDIO_TROUBLESHOOTING.md      🔄 MERGE into main README
RUNTIME_SELECTION_FINAL.md      🔄 MERGE into main README
SOURCE_TREE.md                  ✅ KEEP - developer reference
STEREO_CRACKLING_ANALYSIS.md    ❌ DELETE - debugging notes, obsolete
SUSE_BUILD.md                   🔄 CONSOLIDATE into README build section
UNIFIED_BUILD.md                ❌ DELETE - superseded by RUNTIME_SELECTION
kappanhang-dev.md               ✅ KEEP - developer documentation
```

## Proposed New Structure

```
README.md                    - Main user-facing documentation
doc/
  ├── COMPATIBLE_RIGS.md     - Supported radio models
  ├── HOTKEYS.md             - Keyboard shortcuts
  ├── BUILDING.md            - Build instructions (Linux/SUSE/Debian)
  ├── AUDIO_BACKENDS.md      - PulseAudio vs RtAudio guide
  ├── DEVELOPMENT.md         - Developer docs (merge kappanhang-dev.md + SOURCE_TREE.md)
  └── TROUBLESHOOTING.md     - Common issues and solutions
```

## Action Plan

### 1. Create New README.md (root)
Consolidate:
- Quick start
- Installation
- Basic usage
- Command-line options (from --help)
- Audio backend selection (--rtaudio flag)
- Links to detailed docs

### 2. Create doc/BUILDING.md
Merge from:
- SUSE_BUILD.md
- RTAUDIO_INTEGRATION.md (build sections)
- RTAUDIO_QUICKSTART.md (dependency info)

### 3. Create doc/AUDIO_BACKENDS.md
Merge from:
- RTAUDIO_INTEGRATION.md (technical details)
- RTAUDIO_TROUBLESHOOTING.md
- RUNTIME_SELECTION_FINAL.md
- Buffer tuning guidance

### 4. Create doc/TROUBLESHOOTING.md
Extract from:
- RTAUDIO_TROUBLESHOOTING.md
- Common issues from dev docs
- Audio crackling → buffer size tuning

### 5. Consolidate Development Docs
Merge into doc/DEVELOPMENT.md:
- kappanhang-dev.md
- SOURCE_TREE.md
- RS-BA1 protocol notes

### 6. Keep As-Is
- doc/COMPATIBLE_RIGS.md
- doc/HOTKEYS.md

### 7. Delete Obsolete
- doc/STEREO_CRACKLING_ANALYSIS.md (debugging artifact)
- doc/UNIFIED_BUILD.md (superseded)
- Individual RtAudio docs (merged elsewhere)

## Priority Order

1. **README.md** - critical for first impressions
2. **doc/BUILDING.md** - users need to build it
3. **doc/AUDIO_BACKENDS.md** - explains --rtaudio flag
4. **doc/TROUBLESHOOTING.md** - common issues
5. **doc/DEVELOPMENT.md** - for contributors
6. Cleanup old files

Ready to proceed? I'll create these docs one by one.
