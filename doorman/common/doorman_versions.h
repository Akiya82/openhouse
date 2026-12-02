/* The firmware versions this tree builds, for the firmware itself and for the host side: the driver
   warns about a dongle or radio older than these (the installer ships these same builds), and
   scripts/stage-firmwares.py reads DONGLE_FW_VERSION from here. */
#pragma once

#define DONGLE_FW_VERSION  0x0035
#define DML_VERSION_IDX    0x6A00002Bu        /* Valve nRF52 radios: SteamVR reads it as a unix time; keep it */
                                              /* newer than Valve's (0x5D27B2A9) so nothing "updates" it back */
#define DML_VERSION_HTC    0x0A00001Cu        /* HTC radios (Tracker 3.0 etc.) */
/* The oldest radios this tree's dongles can talk to: the air codec (doorman_lh2p.h) changed with these, and a
   device on an older radio is kept from tracking until its radio is updated. Raise only with a codec change. */
#define DML_RADIO_MIN_IDX  0x6A00002Bu
#define DML_RADIO_MIN_HTC  0x0A00001Cu
