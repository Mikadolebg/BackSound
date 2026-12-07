/* Link library for libSceCustomMusicCore: the toolchain's has the named
   functions only. A name is turned into its NID by create-fself; a
   function whose name is not known is given as __PS4_NID_<NID>, which
   create-fself writes as it is (the way Spotify's companion imports it).
   The names below were checked against the NIDs of firmware 10.50. Never
   run: the console links the real library. */

#define STUB(name) \
    int name(void) \
    { \
        return 0; \
    }

STUB(sceCustomMusicCoreBgmClose)
STUB(sceCustomMusicCoreBgmOpen)
STUB(sceCustomMusicCoreBgmOutput)
STUB(sceCustomMusicCoreBgmSetAudioVolume)
STUB(sceCustomMusicCoreBgmStart)
STUB(sceCustomMusicCoreBgmStop)
STUB(sceCustomMusicCoreGetBgmAuthorityStatus)
STUB(sceCustomMusicCoreGetSystemAudioVolume)
STUB(sceCustomMusicCoreImposeSetPlayStatusInfo2)
STUB(sceCustomMusicCoreImposeSetTrackInfo)
STUB(sceCustomMusicCoreRegisterAppExFunctionTable)
STUB(sceCustomMusicCoreSetSystemAudioVolume)
STUB(sceCustomMusicCoreStartOperation2)
STUB(sceCustomMusicCoreStopOperation)
/* The table of the quick menu's buttons, of 0x50 bytes (daemon/core.c). */
STUB(__PS4_NID_4VoG2aG23vk)
