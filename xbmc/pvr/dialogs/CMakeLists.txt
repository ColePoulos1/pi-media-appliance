set(SOURCES GUIDialogPVRChannelsOSD.cpp
            GUIDialogPVRGuideInfo.cpp
            GUIDialogPVRChannelGuide.cpp
            GUIDialogPVRRadioRDSInfo.cpp
            GUIDialogPVRRecordingInfo.cpp
            GUIDialogPVRRecordingSettings.cpp
            GUIDialogPVRTimerSettings.cpp
            GUIDialogPVRItemsViewBase.cpp)

set(HEADERS GUIDialogPVRChannelsOSD.h
            GUIDialogPVRGuideInfo.h
            GUIDialogPVRChannelGuide.h
            GUIDialogPVRRadioRDSInfo.h
            GUIDialogPVRRecordingInfo.h
            GUIDialogPVRRecordingSettings.h
            GUIDialogPVRTimerSettings.h
            GUIDialogPVRItemsViewBase.h)

core_add_library(pvr_dialogs)
