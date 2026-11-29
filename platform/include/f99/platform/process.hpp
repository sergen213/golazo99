#pragma once
// Process start-up shared by the executables (fifa99, fifa99-launcher, golazo99-setup). No-op on Linux.
// Windows: they are GUI-subsystem programs (no console window when started from a shortcut); started from a
// console, stdout/stderr are attached to it so --help, --self-test and logs still print there. Critical-error
// dialogs ("There is no disk in the drive") are turned off: game detection probes CD drives.
namespace f99::platform {
void initProcess();
}
