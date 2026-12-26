To-do:
Dynamically resize terminal to screen size
Write generic drivers
Add networking
Multi-user support
Add process list and such
Multiple terminal support
Write a compiler
Use EXT4 filesystem and utilize execute flags
Add /dev/ like Linux
Add permission levels, with 0 being full permissions
Add groups like Linux


Instructions:
Delete lines that have been accomplished.
Add lines if the user adds new objectives.
Tackle one goal at a time.

## UCS 0.3 milestone checklist

Target: first stable release, tagged `v0.3` and published as `Lenix v0.3`.

### Terminal and console
- [ ] Dynamically resize the terminal to the active screen size
- [ ] Multiple terminal support

### Processes and users
- [ ] Add process abstraction, scheduler, and process list
- [ ] Multi-user support: users, UIDs, permission levels (`0` = full permissions), and groups

### Storage and devices
- [ ] Writable EXT4 filesystem with execute flags
- [ ] Persistent `pkgman` manifests and repository configuration on disk
- [ ] Write generic drivers
- [ ] Add Linux-like `/dev`

### Networking
- [ ] Add networking support
- [ ] Enable network-dependent `pkgman` commands

### Tooling
- [ ] Write a compiler

### Release gate
- [ ] All 0.3 checklist items completed (or explicitly moved out of scope)
- [ ] `make clean && make` succeeds and `make -C moonshine test` passes
- [ ] QEMU boot/shell/memory/ring-3/keyboard tests pass locally
- [ ] GitHub Actions build and boot tests pass
- [ ] Push `v0.3` tag and verify the `Lenix v0.3` release and `lenix-x86_64.img` asset
