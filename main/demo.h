// The built-in sequence: it plays when the display has no content from the app yet. Platform-neutral.
#pragma once

// Writes the built-in sequence to the sequence store (dm_seq_init first), as the app sends one.
// Returns a DM_ status.
int dm_demo_install(void);
