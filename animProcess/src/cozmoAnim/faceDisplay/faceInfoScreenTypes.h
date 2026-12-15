/**
* File: faceInfoScreenTypes.h
*
* Author: Kevin Yoon
* Created: 03/02/2018
*
* Description: Types of Customer Support Info / Debug face screens
*
* Copyright: Anki, Inc. 2018
*
*/

#ifndef __AnimProcess_CozmoAnim_FaceDisplay_FaceInfoScreenTypes_H_
#define __AnimProcess_CozmoAnim_FaceDisplay_FaceInfoScreenTypes_H_

#include "coretech/common/engine/colorRGBA.h"
#include <string>

namespace Anki {
namespace Vector {
  
struct ColoredTextLine {
  ColoredTextLine(const std::string& text, const ColorRGBA& color = NamedColors::WHITE)
  : text(text), color(color) {}
  std::string text;
  ColorRGBA color;
};

// The names of all the screens that are supported
enum class ScreenName : uint8_t {
  None = 0,
  FAC  = 1, // Needs to be after None

  Reonboard,
  SwitchSlot,

  Pairing,
    
  Main,
  ClearUserData,
  ClearUserDataFail,
  Rebooting,
  Reonboarding,
  SelfTest,
  SelfTestRunning,
  SwitchSlotReboot,
  Network,
  SensorInfo,
  IMUInfo,
  MotorInfo,
  BuildInfo, // Build info
  Camera,
  CameraMotorTest,
  MicInfo,
  MicDirectionClock,
  CustomText,
  MirrorMode, // Like Camera but without links to other screens
  AlexaNotification,   // quick face screen that alexa has a notification (todo: remove)
  AlexaPairing,        // pairing in progress (no timeout)
  AlexaPairingSuccess, // completed pairing (has timeout)
  AlexaPairingExpired, // code expires (has timeout)
  AlexaPairingFailed,  // server error (has timeout)
  ToggleMute, // Quick animation to show change in microphone mute state
  ToF,

  // Start rebuild custom screens
  AutoUpdates,
  BackpackLights,
  BackpackLightsDot,
  BackpackLightsDotBlink,
  BackpackLightsDotFade,
  BackpackLightsMenu,
  BootRecovery,
  CheckForUpdates,
  ClassicVectorTTS,
  Cloudless,
  ConfigurationSubmenu, // Let's you change configurations and has some other useful options
  ConfigurationSubmenu2, // ^
  ConfigurationSubmenu3, // ^^
  DisableAutoUpdates,
  DisableTTSProcessing,
  DTTBEyeSettings,
  DTTBRandomEyes,
  DTTBRandEyesVictorColors,
  OldNewAlexa,
  Reloading,
  RTP,
  RTS,
  SkipOnboarding,
  SleepSettings,
  Snoring,
  ServerInformation,
  SetFrequency,
  Toggle30fps,
  TTS,
  UpdateRebuild,
  Updating,
  UserDataSubmenu,
  // end rebuild custom screens
  
  Count
};

constexpr f32 kDefaultScreenTimeoutDuration_s = 180.f;

} // namespace Vector
} // namespace Anki

#endif // __AnimProcess_CozmoAnim_FaceDisplay_FaceInfoScreenTypes_H_
