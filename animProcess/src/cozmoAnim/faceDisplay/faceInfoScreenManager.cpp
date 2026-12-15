/**
* File: faceDebugDraw.cpp
*
* Author: Lee Crippen
* Created: 12/19/2017
*
* Description: Handles navigation and drawing of the Customer Support Menu / Debug info screens.
*
* Usage: Add drawing functionality as needed from various components.
*        Add a corresponding ScreenName in faceInfoScreenTypes.h.
*        In the new drawing functionality, return early if the ScreenName does not match appropriately.
*
* Copyright: Anki, Inc. 2017
*
*/

#include "coretech/common/engine/colorRGBA.h"
#include "cozmoAnim/alexa/alexa.h"
#include "cozmoAnim/animContext.h"
#include "cozmoAnim/animProcessMessages.h"
#include "cozmoAnim/animation/animationStreamer.h"
#include "cozmoAnim/backpackLights/animBackpackLightComponent.h"
#include "cozmoAnim/connectionFlow.h"
#include "cozmoAnim/faceDisplay/faceDisplay.h"
#include "cozmoAnim/faceDisplay/faceInfoScreen.h"
#include "cozmoAnim/faceDisplay/faceInfoScreenManager.h"
#include "cozmoAnim/micData/micDataSystem.h"
#include "cozmoAnim/robotDataLoader.h"

#include "micDataTypes.h"

#include "coretech/common/shared/array2d_impl.h"
#include "coretech/common/engine/utils/data/dataPlatform.h"
#include "coretech/common/engine/utils/timer.h"
#include "coretech/vision/engine/image.h"
#include "coretech/vision/engine/image_impl.h"
#include "engine/components/lightsConfig.h"
#include "util/console/consoleInterface.h"
#include "util/console/consoleSystem.h"
#include "util/fileUtils/fileUtils.h"
#include "util/helpers/templateHelpers.h"
#include "util/internetUtils/internetUtils.h"
#include "util/logging/DAS.h"

#include "clad/robotInterface/messageRobotToEngine.h"
#include "clad/robotInterface/messageEngineToRobot_sendAnimToRobot_helper.h"
#include "clad/robotInterface/messageRobotToEngine_sendAnimToEngine_helper.h"

#include "json/json.h"
#include "osState/osState.h"
#include "osState/wallTime.h"
#include "opencv2/highgui.hpp"

#include "anki/cozmo/shared/cozmoConfig.h"
#include "anki/cozmo/shared/factory/faultCodes.h"

#include "util/logging/logging.h"
#include "webServerProcess/src/webService.h"

#include <anki/cozmo/shared/cozmoConfig.h>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <thread>
#include <string>

#ifndef SIMULATOR
#include <linux/reboot.h>
#include <sys/reboot.h>
#endif


// ------ I TAKE NO CREDIT, THIS BRANCH SCREEN IS FROM WIREOS ------
// CHANGE THIS TO BE YOUR PROJECT'S NAME AND BRANCH
const std::string OSProject = "1.6-rebuild";
const std::string Creator = "Rebuilt by Emily";
const std::string CreatorWebsite = "https://anki2.ca/";

// Log options
#define LOG_CHANNEL    "FaceInfoScreenManager"

// Forces transition to BLE pairing screen on double button press
// without waiting for actual START_PAIRING message from switchboard.
// Mainly useful in sim, where there is currently no switchboard.
#if defined(SIMULATOR) || defined(STANDALONE_SIM)
#define FORCE_TRANSITION_TO_PAIRING 1
#else
#define FORCE_TRANSITION_TO_PAIRING 0
#endif

// #define ENABLE_SELF_TEST 1

#if !FACTORY_TEST

#endif

namespace Anki {
namespace Vector {

// Default values for text rendering
const Point2f FaceInfoScreenManager::kDefaultTextStartingLoc_pix = {0,10};
const u32 FaceInfoScreenManager::kDefaultTextSpacing_pix = 11;
const f32 FaceInfoScreenManager::kDefaultTextScale = 0.4f;

bool isRestartRequired = false;

bool isDeployed() {
    struct stat info;
    if (stat("/anki-devtools", &info) != 0) {
        return false;
    }
    return S_ISDIR(info.st_mode);
}

bool checkAutoUpdatesOn() {
  if (Util::FileUtils::FileExists("/data/data/user-do-not-auto-update")) {
    return false;
  } else {
    return true;
  }
}

bool namedRobot() {
  if (Util::FileUtils::FileExists("/data/data/customBotName") ||
      Util::FileUtils::FileExists("/data/data/rebuild/customBotName"))
  {
    return true;
  } else {
    return false;
  }
}

// Return true if we can connect to the rebuild accounts api
static bool HasAuthAccess()
{
  return Anki::Util::InternetUtils::CanConnectToHostName("anki2.ca", 7070);
}

// Return true if we can connect to the rebuild OTA server
static bool HasOTAAccess()
{
  return Anki::Util::InternetUtils::CanConnectToHostName("ota.anki2.ca", 443);
}

namespace {
  // Number of tics that a wheel needs to be moving for before it registers
  // as a signal to move the menu cursor
  const u32 kMenuCursorMoveCountThresh = 10;

  const f32 kWheelMotionThresh_mmps = 3.f;

  const f32 kMenuLiftRange_rad = DEG_TO_RAD(45);
  f32 _liftLowestAngle_rad;
  f32 _liftHighestAngle_rad;

  const f32 kMenuHeadRange_rad = DEG_TO_RAD(55);
  f32 _headLowestAngle_rad;
  f32 _headHighestAngle_rad;

  const f32 kMenuAngularTriggerThresh_rad = DEG_TO_RAD(5);

  // Variables for performing connectivity checks in threads
  // and triggering redrawing of screens
  std::atomic<bool> _hasAuthAccess{false};
  std::atomic<bool> _hasOTAAccess{false};
  std::atomic<bool> _redrawNetwork{false};
  std::atomic<bool> _testingNetwork{true};
  std::atomic<CloudMic::ConnectionCode> _networkStatus{CloudMic::ConnectionCode::Connectivity};

  // How often connectivity checks are performed while on 
  // Main and Network screens.
  const u32 kIPCheckPeriod_sec = 20;
  
  const f32 kAlexaTimeout_s = 5.0f;

  const char* kAlexaIconSpriteName = "face_alexa_icon";

  // TODO (VIC-11606): don't use timeout for mute
  // CONSOLE_VAR_RANGED(f32, kToggleMuteTimeout_s, "FaceInfoScreenManager", 1.2f, 0.001f, 3.0f);
  CONSOLE_VAR_RANGED(f32, kAlexaNotificationTimeout_s, "FaceInfoScreenManager", 2.0f, 0.001f, 3.0f);

  // How long the button needs to be pressed for before it should trigger shutdown animation
  CONSOLE_VAR( u32, kButtonPressDurationForShutdown_ms, "FaceInfoScreenManager", 500 );
#if ANKI_DEV_CHEATS
  // Fake one of several types of button presses. This value will get reset immediately, so to
  // run it again from the web interface, first set it to NoOp
  CONSOLE_VAR_ENUM(int, kFakeButtonPressType, "FaceInfoScreenManager", 0, "NoOp,singlePressDetected,doublePressDetected");
#endif
}


FaceInfoScreenManager::FaceInfoScreenManager()
: _scratchDrawingImg(new Vision::ImageRGB565())
, _wheelMovingForwardsCount(0)
, _wheelMovingBackwardsCount(0)
, _liftTriggerReady(false)
, _headTriggerReady(false)
, _debugInfoScreensUnlocked(true)
, _currScreen(nullptr)
, _webService(nullptr)
{
  _scratchDrawingImg->Allocate(FACE_DISPLAY_HEIGHT, FACE_DISPLAY_WIDTH);

  _calmModeMsgOnNone.enable = false;

  memset(&_customText, 0, sizeof(_customText));
}


void FaceInfoScreenManager::Init(Anim::AnimContext* context, Anim::AnimationStreamer* animStreamer)
{
  DEV_ASSERT(context != nullptr, "FaceInfoScreenManager.Init.NullContext");

  _context = context;
  _animationStreamer = animStreamer;

  // allow us to send debug info out to the web server
  _webService = context->GetWebService();

  // screen/menu item definitons
  #define ADD_SCREEN(name, gotoScreen) \
    _screenMap.emplace(std::piecewise_construct, \
                       std::forward_as_tuple(ScreenName::name), \
                       std::forward_as_tuple(ScreenName::name, ScreenName::gotoScreen));

  #define ADD_SCREEN_WITH_TEXT(name, gotoScreen, staticText) \
  { \
    std::vector<std::string> temp = staticText; \
    _screenMap.emplace(std::piecewise_construct, \
                       std::forward_as_tuple(ScreenName::name), \
                       std::forward_as_tuple(ScreenName::name, ScreenName::gotoScreen, temp)); \
  }

  #define ADD_SCREEN_WITH_COLORED_TEXT(name, gotoScreen, ...) \
  { \
    std::vector<ColoredTextLine> temp = { __VA_ARGS__ }; \
    _screenMap.emplace(std::piecewise_construct, \
                      std::forward_as_tuple(ScreenName::name), \
                      std::forward_as_tuple(ScreenName::name, ScreenName::gotoScreen, temp)); \
  }

  #define ADD_MENU_ITEM(screen, itemText, gotoScreen) \
    GetScreen(ScreenName::screen)->AppendMenuItem(itemText, ScreenName::gotoScreen);

  #define ADD_COLORED_MENU_ITEM(screen, itemText, gotoScreen, color) \
    GetScreen(ScreenName::screen)->AppendMenuItem(itemText, ScreenName::gotoScreen, color);

  #define ADD_MENU_ITEM_WITH_ACTION(screen, itemText, action) \
    GetScreen(ScreenName::screen)->AppendMenuItem(itemText, action);

  #define ADD_COLORED_MENU_ITEM_WITH_ACTION(screen, itemText, action) \
    GetScreen(ScreenName::screen)->AppendMenuItem(itemText, action, color);

  #define SET_TIMEOUT(screen, timeout_sec, timeoutScreen) \
    GetScreen(ScreenName::screen)->SetTimeout(timeout_sec, ScreenName::timeoutScreen);

  #define DISABLE_TIMEOUT(screen) \
    GetScreen(ScreenName::screen)->SetTimeout(0.f, ScreenName::screen);

  #define SET_ENTER_ACTION(screen, lambda) \
    GetScreen(ScreenName::screen)->SetEnterScreenAction(lambda);

  #define SET_EXIT_ACTION(screen, lambda) \
    GetScreen(ScreenName::screen)->SetExitScreenAction(lambda);

  if (!Util::Data::DataPlatform::readAsJson(kTogglesPath, _toggles)) {
    _toggles["classicAlexa"]        = Util::FileUtils::FileExists("/data/data/rebuild/old-alexa");
    _toggles["disablePersonCheck"]  = Util::FileUtils::FileExists("/data/data/rebuild/dont-look-for-people-at-night");
    _toggles["disableReactToSound"] = Util::FileUtils::FileExists("/data/data/rebuild/dont-react-to-sound-at-night");
    _toggles["dttbRandomEyes"]      = Util::FileUtils::FileExists("/data/data/rebuild/dttb-eye-randomizer");
    _toggles["snoringDisabled"]     = Util::FileUtils::FileExists("/data/data/rebuild/dont-snore-at-night");
    _toggles["wireOSLights"]        = Util::FileUtils::FileExists("/data/data/wirelights");
    _context->GetDataPlatform()->writeAsJson(kTogglesPath, _toggles);

    Util::FileUtils::DeleteFile("/data/data/rebuild/old-alexa");
    Util::FileUtils::DeleteFile("/data/data/rebuild/dont-snore-at-night");
    Util::FileUtils::DeleteFile("/data/data/rebuild/dont-look-for-people-at-night");
    Util::FileUtils::DeleteFile("/data/data/rebuild/dont-react-to-sound-at-night");
    Util::FileUtils::DeleteFile("/data/data/rebuild/dttb-eye-randomizer");
    Util::FileUtils::DeleteFile("/data/data/wirelights");
  }

  // =============== Screens ==================
  // Screens we don't want users to have access to
  // * Microphone visualization
  // * Camera
  const bool hideSpecialDebugScreens = (FACTORY_TEST && Factory::GetEMR()->fields.PLAYPEN_PASSED_FLAG) || !ANKI_DEV_CHEATS;  // TODO: Use this line in master

  // Start rebuild custom screens

  // Alexa
  ADD_SCREEN_WITH_COLORED_TEXT(OldNewAlexa, OldNewAlexa, {ColoredTextLine(_classicAlexa ? "USE MODERN ALEXA?" : "USE BETA ALEXA?", NamedColors::GREEN)});

  // Backpack lights
  ADD_SCREEN_WITH_COLORED_TEXT(BackpackLights, BackpackLights, {ColoredTextLine(_wireoslights() ? "USE ANKI LIGHTS?" : "USE WIREOS LIGHTS?", _wireoslights() ? NamedColors::GREEN : NamedColors::RED)});
  ADD_SCREEN_WITH_COLORED_TEXT(BackpackLightsMenu, BackpackLightsMenu, {ColoredTextLine("BACKPACK SETTINGS", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(BackpackLightsDot, BackpackLightsDot, {ColoredTextLine("DOT LIGHT SETTINGS", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(BackpackLightsDotBlink, BackpackLightsDotBlink, {ColoredTextLine("BLINK DOT LIGHT?", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(BackpackLightsDotFade, BackpackLightsDotFade, {ColoredTextLine("FADE DOT LIGHT?", NamedColors::GREEN)});

  // Cloudless
  ADD_SCREEN_WITH_COLORED_TEXT(Cloudless, Cloudless, {ColoredTextLine(_cloudlessEnabled ? "USE NORMAL CLOUD?" : "USE VIC-CLOUDLESS?", NamedColors::CYAN)});

  // Config submenus
  ADD_SCREEN_WITH_COLORED_TEXT(ConfigurationSubmenu, ConfigurationSubmenu, {ColoredTextLine("CONFIGURATION PAGE 1", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(ConfigurationSubmenu2, ConfigurationSubmenu2, {ColoredTextLine("CONFIGURATION PAGE 2", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(ConfigurationSubmenu3, ConfigurationSubmenu3, {ColoredTextLine("CONFIGURATION PAGE 3", NamedColors::GREEN)});

  // CPUfreq
  ADD_SCREEN_WITH_COLORED_TEXT(SetFrequency, SetFrequency, {ColoredTextLine("SET SPEED TO?", NamedColors::ORANGE)});

  // DTTB
  ADD_SCREEN_WITH_COLORED_TEXT(DTTBEyeSettings, DTTBEyeSettings, {ColoredTextLine("DTTB SETTINGS", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(DTTBRandomEyes, DTTBRandomEyes, {ColoredTextLine(_dttbUseRandomEyes ? "USE NORMAL EYES?" : "USE RANDOM EYES?", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(DTTBRandEyesVictorColors, DTTBRandEyesVictorColors, {ColoredTextLine(_dttbUseVictorColors ? "USE RAND COLORS?" : "USE STOCK COLORS?", NamedColors::GREEN)});

  // FPS
  ADD_SCREEN_WITH_COLORED_TEXT(Toggle30fps, Toggle30fps, {ColoredTextLine(_using30fps() ? "TOGGLE 60 FPS?" : "TOGGLE 30 FPS?", NamedColors::GREEN)});

  // Sleeping
  ADD_SCREEN_WITH_COLORED_TEXT(RTS, RTS, {ColoredTextLine(_disableReactToSound ? "ENABLE RTS?" : "DISABLE RTS?", NamedColors::CYAN)});
  ADD_SCREEN_WITH_COLORED_TEXT(RTP, RTP, {ColoredTextLine(_disablePersonCheck ? "ENABLE RTP?" : "DISABLE RTP?", NamedColors::CYAN)});
  ADD_SCREEN_WITH_COLORED_TEXT(SleepSettings, SleepSettings, {ColoredTextLine("SLEEP SETTINGS", NamedColors::CYAN)});
  ADD_SCREEN_WITH_COLORED_TEXT(Snoring, Snoring, {_snoringDisabled ? "ENABLE SNORING?" : "DISABLE SNORING?", NamedColors::CYAN});

  // Recovery
  ADD_SCREEN_WITH_COLORED_TEXT(BootRecovery, BootRecovery, {ColoredTextLine("RECOVERY MODE?", NamedColors::ORANGE)});

  // Onboarding
  ADD_SCREEN_WITH_COLORED_TEXT(Reonboard, Reonboard, {ColoredTextLine("REONBOARD?", NamedColors::ORANGE)});
  ADD_SCREEN_WITH_COLORED_TEXT(SkipOnboarding, SkipOnboarding, ColoredTextLine("SKIP ONBOARDING?", NamedColors::GREEN))

  // Switch slot
  ADD_SCREEN_WITH_COLORED_TEXT(SwitchSlot, SwitchSlot, {ColoredTextLine("SWAP SYS SLOT?", NamedColors::ORANGE)});

  // Transitions
  ADD_SCREEN_WITH_COLORED_TEXT(Reloading, Reloading, {ColoredTextLine("RELOADING...", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(Reonboarding, Reonboarding, {ColoredTextLine("REONBOARDING...", NamedColors::ORANGE)});
  ADD_SCREEN_WITH_COLORED_TEXT(SwitchSlotReboot, SwitchSlotReboot, {ColoredTextLine("SWITCHING SLOT...", NamedColors::ORANGE)});

  // TTS
  ADD_SCREEN_WITH_COLORED_TEXT(TTS, TTS, {ColoredTextLine("TTS SETTINGS", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(DisableTTSProcessing, DisableTTSProcessing, {ColoredTextLine(_disableTTSProcessing ? "ENABLE TTS PROC?" : "DISABLE TTS PROC?", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(ClassicVectorTTS, ClassicVectorTTS, {ColoredTextLine(_classicVectorTTS ? "USE MODERN TTS?" : "USE 0.11 TTS?", NamedColors::GREEN)});

  // Update related things
  ADD_SCREEN_WITH_COLORED_TEXT(AutoUpdates, AutoUpdates, {ColoredTextLine("UPDATE SETTINGS", NamedColors::GREEN)});
  ADD_SCREEN_WITH_COLORED_TEXT(DisableAutoUpdates, DisableAutoUpdates, {ColoredTextLine(checkAutoUpdatesOn() ? "DISABLE UPDATES?" : "ENABLE UPDATES?", NamedColors::GREEN)});
  // end rebuild custom screens

  ADD_SCREEN_WITH_COLORED_TEXT(UserDataSubmenu, UserDataSubmenu, ColoredTextLine("DATA OPTIONS", NamedColors::GREEN));
  ADD_SCREEN_WITH_COLORED_TEXT(ClearUserData, Main, {ColoredTextLine("CLEAR USER DATA?", NamedColors::RED)});
  ADD_SCREEN_WITH_COLORED_TEXT(ClearUserDataFail, Main, {ColoredTextLine("CLEAR USER DATA FAILED", NamedColors::RED)});
  ADD_SCREEN_WITH_COLORED_TEXT(Rebooting, Rebooting, {ColoredTextLine("REBOOTING...", NamedColors::GREEN)});

  ADD_SCREEN_WITH_COLORED_TEXT(SelfTest, Main, {ColoredTextLine("START SELF TEST?", NamedColors::GREEN)});


  ADD_SCREEN(None, None);
  ADD_SCREEN(Pairing, Pairing);
  ADD_SCREEN(FAC, None);
  ADD_SCREEN(CustomText, None);
  ADD_SCREEN(Main, Network);
  ADD_SCREEN(SelfTestRunning, SelfTestRunning)
  ADD_SCREEN(Network, ServerInformation);
  ADD_SCREEN(ServerInformation, SensorInfo);
  ADD_SCREEN(SensorInfo, IMUInfo);
  ADD_SCREEN(IMUInfo, MotorInfo);
  ADD_SCREEN(MotorInfo, MicInfo);
  ADD_SCREEN(MirrorMode, MirrorMode);
  ADD_SCREEN(AlexaPairing, AlexaPairing);
  ADD_SCREEN(AlexaPairingSuccess, AlexaPairingSuccess);
  ADD_SCREEN(AlexaPairingFailed, AlexaPairingFailed);
  ADD_SCREEN(AlexaPairingExpired, AlexaPairingExpired);
  ADD_SCREEN(ToggleMute, ToggleMute);
  ADD_SCREEN(AlexaNotification, AlexaNotification);
  
  if (hideSpecialDebugScreens) {
    ADD_SCREEN(MicInfo, BuildInfo);
    ADD_SCREEN(BuildInfo, Main) // Last screen cycles back to Main
  } else {
    ADD_SCREEN(MicInfo, MicDirectionClock);
  }

  ADD_SCREEN(MicDirectionClock, Camera);
  ADD_SCREEN(CameraMotorTest, Camera);
  
  if(IsWhiskey())
  {
    ADD_SCREEN(Camera, ToF);
    ADD_SCREEN(ToF, BuildInfo);    // Last screen cycles back to Main
  }
  else
  {
    ADD_SCREEN(Camera, BuildInfo);
  }

  ADD_SCREEN(BuildInfo, Main);

  const std::string backText = "BACK";
  const std::string confirmText = "CONFIRM";
  const std::string exitText = "EXIT";

  // ========== Screen Customization ========= 
  // Enter/Exit fcns, menu items, timeouts

  // === None screen ===
  auto noneEnterFcn = [this]() {
    // Restore power mode as specified by engine
    SendAnimToRobot(_calmModeMsgOnNone);

    // Create the inital save files dir
    if (!Util::FileUtils::DirectoryExists("/data/data/rebuild/")) {
      Util::FileUtils::CreateDirectory("/data/data/rebuild/");
    }

    if (FACTORY_TEST) {
      InitConnectionFlow(_animationStreamer);
    }
  };
  auto noneExitFcn = []() {
    // Disable calm mode
    RobotInterface::CalmPowerMode msg;
    msg.enable = false;
    SendAnimToRobot(std::move(msg));
  };
  SET_ENTER_ACTION(None, noneEnterFcn);
  SET_EXIT_ACTION(None, noneExitFcn);

  // === FAC screen ===
  auto facEnterFcn = [this]() {
    DrawFAC();
  };
  SET_ENTER_ACTION(FAC, facEnterFcn);
  DISABLE_TIMEOUT(FAC);


  // === Pairing screen ===
  // Never timeout. Let switchboard handle timeouts.
  DISABLE_TIMEOUT(Pairing);


  // === Custom screen ===
  // Give the customText screen an exit action of resetting its timeout back to default, 
  // since elsewhere we modify it when using it
  auto customTextEnterFcn = [this]() {
    DrawCustomText();
  };
  auto customTextExitFcn = [this]() {
    SET_TIMEOUT(CustomText, kDefaultScreenTimeoutDuration_s, None);
  };
  SET_ENTER_ACTION(CustomText, customTextEnterFcn);
  SET_EXIT_ACTION(CustomText, customTextExitFcn);

  // === Main screen ===
  auto mainEnterFcn = [this]() {
    DrawMain();
  };
  SET_ENTER_ACTION(Main, mainEnterFcn);

  ADD_MENU_ITEM(Main, exitText, None);
#ifndef STANDALONE_SIM
  ADD_MENU_ITEM(Main, IsXray() ? "DATA" : "DATA OPTIONS", UserDataSubmenu);
#endif
  ADD_MENU_ITEM(Main, IsXray() ? "CONF" : "CONFIGURATION", ConfigurationSubmenu);

#ifndef STANDALONE_SIM
  // === User Data Menu ===
  ADD_MENU_ITEM(UserDataSubmenu, exitText, Main);
  ADD_MENU_ITEM(UserDataSubmenu, "REONBOARD", Reonboard);
  ADD_MENU_ITEM(UserDataSubmenu, "SKIP ONBOARDING", SkipOnboarding)
  ADD_MENU_ITEM(UserDataSubmenu, "CLEAR USER DATA", ClearUserData);
  DISABLE_TIMEOUT(UserDataSubmenu);
#endif

  // === Self test screen ===
  ADD_MENU_ITEM(SelfTest, backText, ConfigurationSubmenu);
  FaceInfoScreen::MenuItemAction confirmSelfTest = [animStreamer, this]() {
    animStreamer->Abort();
    animStreamer->EnableKeepFaceAlive(false, 0);
    _context->GetBackpackLightComponent()->SetSelfTestRunning(true);
    RobotInterface::SendAnimToEngine(RobotInterface::StartSelfTest());
    return ScreenName::SelfTestRunning;
  };
  ADD_MENU_ITEM_WITH_ACTION(SelfTest, confirmText, confirmSelfTest);
  DISABLE_TIMEOUT(SelfTestRunning);

#ifndef STANDALONE_SIM
  FaceInfoScreen::MenuItemAction confirmSkipOnboarding = []() {
    (void)system("curl 'http://localhost:8888/consolefunccall' -X POST --data-raw 'func=Exit Onboarding - Mark Complete&args=' &");
    return ScreenName::None;
  };
  ADD_MENU_ITEM(SkipOnboarding, backText, UserDataSubmenu);
  ADD_MENU_ITEM_WITH_ACTION(SkipOnboarding, confirmText, confirmSkipOnboarding);

  // Clear User Data menu
  FaceInfoScreen::MenuItemAction confirmClearUserData = [this]() {
    // Write this file to indicate that the data partition should be wiped on reboot
    if (!Util::FileUtils::WriteFile("/run/wipe-data", "1")) {
      LOG_WARNING("FaceInfoScreenManager.ClearUserData.Failed", "");
      return ScreenName::ClearUserDataFail;
    }

    // Reboot robot for clearing to take effect
    LOG_INFO("FaceInfoScreenManager.ClearUserData.Rebooting", "");
    this->Reboot();
    return ScreenName::Rebooting;
  };
  ADD_MENU_ITEM(ClearUserData, backText, UserDataSubmenu);
  ADD_MENU_ITEM_WITH_ACTION(ClearUserData, confirmText, confirmClearUserData);
  SET_TIMEOUT(ClearUserDataFail, 3.f, UserDataSubmenu);
#endif

  // === Network screen ===
  auto networkEnterFcn = [this]() {
    DrawNetwork();
  };
  SET_ENTER_ACTION(Network, networkEnterFcn);

  // === Server screen ===
  auto serverEnterFcn = [this]() {
    DrawServerInfo();
  };
  SET_ENTER_ACTION(ServerInformation, serverEnterFcn);

#ifndef STANDALONE_SIM
  // === Reonboard screen ===
  FaceInfoScreen::MenuItemAction confirmReonboard = [] {
    LOG_INFO("FaceInfoScreenManager.Reonboard.Confirmed", "");
    (void)system("cd /data/data/com.anki.victor/persistent && rm -f onboarding/onboardingState.json token/token.jwt ../../server_config.json");
    (void)system("curl 'http://localhost:8080/api/extra/restartvic' &");
    return ScreenName::Reonboarding;
  };
  ADD_MENU_ITEM(Reonboard, backText, UserDataSubmenu);
  ADD_MENU_ITEM_WITH_ACTION(Reonboard, confirmText, confirmReonboard);
  DISABLE_TIMEOUT(Reonboard);
#endif

  // === Screen 1 ===
  ADD_MENU_ITEM(ConfigurationSubmenu, exitText, Main);
  ADD_MENU_ITEM(ConfigurationSubmenu, "SELF TEST", SelfTest);
#ifndef STANDALONE_SIM
  ADD_MENU_ITEM(ConfigurationSubmenu, "CHANGE SLOT", SwitchSlot);
  ADD_MENU_ITEM(ConfigurationSubmenu, "ENTER RECOVERY", BootRecovery);
#endif
  ADD_MENU_ITEM(ConfigurationSubmenu, "BACKPACK SETTINGS", BackpackLightsMenu);
  DISABLE_TIMEOUT(ConfigurationSubmenu)

  // === Screen 2 ===
  ADD_MENU_ITEM(ConfigurationSubmenu2, exitText, Main);
  ADD_MENU_ITEM(ConfigurationSubmenu2, _using30fps() ? "TOGGLE 60 FPS" : "TOGGLE 30 FPS", Toggle30fps);
  ADD_MENU_ITEM(ConfigurationSubmenu2, "SLEEP SETTINGS", SleepSettings);
#ifndef STANDALONE_SIM
  ADD_MENU_ITEM(ConfigurationSubmenu2, "UPDATE SETTINGS", AutoUpdates);
  ADD_MENU_ITEM(ConfigurationSubmenu2, "CHANGE PERF PROFILE", SetFrequency);
#endif
  DISABLE_TIMEOUT(ConfigurationSubmenu2)

  // === Screen 3 ===
  ADD_MENU_ITEM(ConfigurationSubmenu3, exitText, Main);
  ADD_MENU_ITEM(ConfigurationSubmenu3, "TTS SETTINGS", TTS)
  ADD_MENU_ITEM(ConfigurationSubmenu3, _classicAlexa ? "USE MODERN ALEXA" : "USE BETA ALEXA", OldNewAlexa);
  if (Util::FileUtils::DirectoryExists("/anki/data/cloudswitch/")) {
    ADD_MENU_ITEM(ConfigurationSubmenu3, _cloudlessEnabled ? "USE NORMAL CLOUD" : "USE VIC-CLOUDLESS", Cloudless);
  }
  ADD_MENU_ITEM(ConfigurationSubmenu3, "DTTB EYE SETTINGS", DTTBEyeSettings);
  DISABLE_TIMEOUT(ConfigurationSubmenu3)

#ifndef STANDALONE_SIM
  // === SwitchSlot screen ===
  FaceInfoScreen::MenuItemAction confirmSlotSwitch = [this] {
    LOG_INFO("FaceInfoScreenManager.SwitchSlot.Confirmed", "");
    (void)system("/bin/sysswitch");
    this->Reboot();
    return ScreenName::SwitchSlotReboot;
  };
  ADD_MENU_ITEM(SwitchSlot, backText, ConfigurationSubmenu);
  ADD_MENU_ITEM_WITH_ACTION(SwitchSlot, confirmText, confirmSlotSwitch);
#endif

  ADD_MENU_ITEM(BackpackLightsMenu, backText, ConfigurationSubmenu);
  if (_userlights()) {
    ADD_MENU_ITEM(BackpackLightsMenu, "CUSTOM LIGHTS ON", BackpackLightsMenu);
  } else if (_wireoslights()) {
    ADD_MENU_ITEM(BackpackLightsMenu, "ANKI LIGHTS", BackpackLights);
  } else {
    ADD_MENU_ITEM(BackpackLightsMenu, "WIREOS LIGHTS", BackpackLights);
  }
  ADD_MENU_ITEM(BackpackLightsMenu, "DOT LIGHT SETTINGS", BackpackLightsDot);

  // === Swap backpack lights screen ===
  FaceInfoScreen::MenuItemAction confirmToggleWireOSAnkiLights = [this] {
    LOG_INFO("FaceInfoScreenManager.Swaplights.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "wireOSLights", !RebuildToggles::GetBool("wireOSLights"));

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu;
  };
  ADD_MENU_ITEM(BackpackLights, backText, BackpackLightsMenu);
  ADD_MENU_ITEM_WITH_ACTION(BackpackLights, confirmText, confirmToggleWireOSAnkiLights);

  ADD_MENU_ITEM(BackpackLightsDot, backText, BackpackLightsMenu);
  ADD_MENU_ITEM(BackpackLightsDot, "TOGGLE FADING", BackpackLightsDotFade);
  ADD_MENU_ITEM(BackpackLightsDot, "TOGGLE BLINKING", BackpackLightsDotBlink);

  // === Fade dot light screen ===
  FaceInfoScreen::MenuItemAction confirmToggleDotLightFade = [this] {
    LOG_INFO("FaceInfoScreenManager.BlinkDotLight.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "fadeDotLight", !RebuildToggles::GetBool("fadeDotLight"));

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu;
  };
  ADD_MENU_ITEM(BackpackLightsDotFade, backText, BackpackLightsDot);
  ADD_MENU_ITEM_WITH_ACTION(BackpackLightsDotFade, confirmText, confirmToggleDotLightFade);

  // === Blink dot light screen ===
  FaceInfoScreen::MenuItemAction confirmToggleDotLightBlink = [this] {
    LOG_INFO("FaceInfoScreenManager.BlinkDotLight.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "blinkDotLight", !RebuildToggles::GetBool("blinkDotLight"));

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu;
  };
  ADD_MENU_ITEM(BackpackLightsDotBlink, backText, BackpackLightsDot);
  ADD_MENU_ITEM_WITH_ACTION(BackpackLightsDotBlink, confirmText, confirmToggleDotLightBlink);

#ifndef STANDALONE_SIM
  // === Recovery screen ===
  FaceInfoScreen::MenuItemAction confirmBootRecovery = [] {
    LOG_INFO("FaceInfoScreenManager.Recovery.Confirmed", "");
    (void)system("/usr/sbin/reboot recovery");
    return ScreenName::Rebooting;
  };
  ADD_MENU_ITEM(BootRecovery, backText, ConfigurationSubmenu);
  ADD_MENU_ITEM_WITH_ACTION(BootRecovery, confirmText, confirmBootRecovery);

  // === Change CPU/RAM speed ===
  FaceInfoScreen::MenuItemAction confirmSetSpeedReg = [] {
    LOG_INFO("FaceInfoScreenManager.ChangeFrequency.ConfirmedRegular", "");
    (void)system("curl 'http://localhost:8080/api/mods/FreqChange/set?freq=0' &");
    return ScreenName::ConfigurationSubmenu2;
  };

  FaceInfoScreen::MenuItemAction confirmSetSpeedBal = [] {
    LOG_INFO("FaceInfoScreenManager.ChangeFrequency.ConfirmedBalanced", "");
    (void)system("curl 'http://localhost:8080/api/mods/FreqChange/set?freq=1' &");
    return ScreenName::ConfigurationSubmenu2;
  };

  FaceInfoScreen::MenuItemAction confirmSetSpeedPerf= [] {
    LOG_INFO("FaceInfoScreenManager.ChangeFrequency.ConfirmedPerf", "");
    (void)system("curl 'http://localhost:8080/api/mods/FreqChange/set?freq=2' &");
    return ScreenName::ConfigurationSubmenu2;
  };
  ADD_MENU_ITEM(SetFrequency, backText, ConfigurationSubmenu2);
  ADD_MENU_ITEM_WITH_ACTION(SetFrequency, "REGULAR", confirmSetSpeedReg);
  ADD_MENU_ITEM_WITH_ACTION(SetFrequency, "BALANCED", confirmSetSpeedBal);
  ADD_MENU_ITEM_WITH_ACTION(SetFrequency, "PERFORMANCE", confirmSetSpeedPerf);
#endif

  // === Enable/disable 30 fps ===
  FaceInfoScreen::MenuItemAction confirmToggle30fps = [] {
    LOG_INFO("FaceInfoScreenManager.Swaplights.Confirmed", "");
    if (!_using30fps()) {
      Util::FileUtils::WriteFile("/data/data/rebuild/using-30-fps", "");
    } else {
      Util::FileUtils::DeleteFile("/data/data/rebuild/using-30-fps");
    }

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu2;
  };
  ADD_MENU_ITEM(Toggle30fps, backText, ConfigurationSubmenu2);
  ADD_MENU_ITEM_WITH_ACTION(Toggle30fps, confirmText, confirmToggle30fps);

#ifndef STANDALONE_SIM
  // === Update Settings ===
  FaceInfoScreen::MenuItemAction confirmAutoUpdates = [] {
    LOG_INFO("FaceInfoScreenManager.AutoUpdates.Confirmed", "");
    if (checkAutoUpdatesOn()) {
      Util::FileUtils::WriteFile("/data/data/user-do-not-auto-update", "");
    } else {
      Util::FileUtils::DeleteFile("/data/data/user-do-not-auto-update");
    }

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu2;
  };
  ADD_MENU_ITEM(AutoUpdates, backText, ConfigurationSubmenu2);
  ADD_MENU_ITEM(AutoUpdates, checkAutoUpdatesOn() ? "DISABLE UPDATING" : "ENABLE UPDATING", DisableAutoUpdates);
  ADD_MENU_ITEM(DisableAutoUpdates, backText, AutoUpdates);
  ADD_MENU_ITEM_WITH_ACTION(DisableAutoUpdates, confirmText, confirmAutoUpdates);
  DISABLE_TIMEOUT(AutoUpdates);
#endif

  // Sleep settings
  ADD_MENU_ITEM(SleepSettings, backText, ConfigurationSubmenu2);
  ADD_MENU_ITEM(SleepSettings, _disablePersonCheck ? "ENABLE RTP" : "DISABLE RTP", RTP);
  ADD_MENU_ITEM(SleepSettings, _disableReactToSound ? "ENABLE RTS" : "DISABLE RTS", RTS);
  ADD_MENU_ITEM(SleepSettings, _snoringDisabled ? "ENABLE SNORING" : "DISABLE SNORING", Snoring);

  // === Toggle Snoring ===
  FaceInfoScreen::MenuItemAction confirmToggleSnoring = [this] {
    LOG_INFO("FaceInfoScreenManager.Snoring.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "snoringDisabled", !_snoringDisabled);
    isRestartRequired = true;

    return ScreenName::SleepSettings;
  };
  ADD_MENU_ITEM(Snoring, backText, SleepSettings);
  ADD_MENU_ITEM_WITH_ACTION(Snoring, confirmText, confirmToggleSnoring);

  // === Toggle React to Person ===
  FaceInfoScreen::MenuItemAction confirmToggleRTP = [this] {
    LOG_INFO("FaceInfoScreenManager.ReacttoPerson.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "disablePersonCheck", !_disablePersonCheck);

    isRestartRequired = true;

    return ScreenName::SleepSettings;
  };
  ADD_MENU_ITEM(RTP, backText, SleepSettings);
  ADD_MENU_ITEM_WITH_ACTION(RTP, confirmText, confirmToggleRTP);

  // === Toggle React to Sound ===
  FaceInfoScreen::MenuItemAction confirmToggleRTS = [this] {
    LOG_INFO("FaceInfoScreenManager.ReacttoSound.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "disableReactToSound", !_disableReactToSound);

    isRestartRequired = true;

    return ScreenName::SleepSettings;
  };
  ADD_MENU_ITEM(RTS, backText, SleepSettings);
  ADD_MENU_ITEM_WITH_ACTION(RTS, confirmText, confirmToggleRTS);

  // DTTB SETTINGS
  ADD_MENU_ITEM(DTTBEyeSettings, backText, ConfigurationSubmenu3);
  ADD_MENU_ITEM(DTTBEyeSettings, _dttbUseRandomEyes ? "USE NORMAL EYES" : "USE RANDOM EYES", DTTBRandomEyes)
  ADD_MENU_ITEM(DTTBEyeSettings, _dttbUseVictorColors ? "USE RAND COLORS" : "USE STOCK COLORS", DTTBRandEyesVictorColors)

  // === DTTB random eye colors screen ===
  FaceInfoScreen::MenuItemAction confirmToggleDTTBEyes = [this] {
    LOG_INFO("FaceInfoScreenManager.SwapDTTBEyes.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "dttbRandomEyes", !_dttbUseRandomEyes);

    isRestartRequired = true;

    return ScreenName::DTTBEyeSettings;
  };
  ADD_MENU_ITEM(DTTBRandomEyes, backText, DTTBEyeSettings);
  ADD_MENU_ITEM_WITH_ACTION(DTTBRandomEyes, confirmText, confirmToggleDTTBEyes);

  // === DTTB random eye colors use preset colors screen ===
  FaceInfoScreen::MenuItemAction confirmToggleDTTBEyesVictorColors = [this] {
    LOG_INFO("FaceInfoScreenManager.SwapDTTBEyes.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "dttbRandomEyesStockColors", !_dttbUseVictorColors);

    isRestartRequired = true;

    return ScreenName::DTTBEyeSettings;
  };
  ADD_MENU_ITEM(DTTBRandEyesVictorColors, backText, DTTBEyeSettings);
  ADD_MENU_ITEM_WITH_ACTION(DTTBRandEyesVictorColors, confirmText, confirmToggleDTTBEyesVictorColors);

  // TTS settings
  ADD_MENU_ITEM(TTS, backText, ConfigurationSubmenu3);
  ADD_MENU_ITEM(TTS, _classicVectorTTS ? "USE MODERN TTS" : "USE 0.11 TTS", ClassicVectorTTS);
  ADD_MENU_ITEM(TTS, _disableTTSProcessing ? "ENABLE TTS PROC?" : "DISABLE TTS PROC?", DisableTTSProcessing);

  // === Old/New TTS screen ===
  FaceInfoScreen::MenuItemAction confirmOldNewTTS = [this] {
    LOG_INFO("FaceInfoScreenManager.OldNewTTS.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "classicVectorTTS", !_classicVectorTTS);
    isRestartRequired = true;

    return ScreenName::TTS;
  };
  ADD_MENU_ITEM(ClassicVectorTTS, backText, TTS);
  ADD_MENU_ITEM_WITH_ACTION(ClassicVectorTTS, confirmText, confirmOldNewTTS);

  // === Enable/Disable TTS processing screen ===
  FaceInfoScreen::MenuItemAction confirmEnableDisableTTSProc = [this] {
    LOG_INFO("FaceInfoScreenManager.EnableDisableTTSProc.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "disableTTSProcessing", !_disableTTSProcessing);
    isRestartRequired = true;

    return ScreenName::TTS;
  };
  ADD_MENU_ITEM(DisableTTSProcessing, backText, TTS);
  ADD_MENU_ITEM_WITH_ACTION(DisableTTSProcessing, confirmText, confirmEnableDisableTTSProc);

  // === Old/New alexa screen ===
  FaceInfoScreen::MenuItemAction confirmOldNewAlexa = [this] {
    LOG_INFO("FaceInfoScreenManager.OldNewAlexa.Confirmed", "");
    RebuildToggles::SetBool(_context->GetDataPlatform(), "classicAlexa", !_classicAlexa);
    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu3;
  };
  ADD_MENU_ITEM(OldNewAlexa, backText, ConfigurationSubmenu3);
  ADD_MENU_ITEM_WITH_ACTION(OldNewAlexa, confirmText, confirmOldNewAlexa);

  // === Cloudless screen ===
  FaceInfoScreen::MenuItemAction confirmToggleCloudless = [this] {
    LOG_INFO("FaceInfoScreenManager.Cloudless.Confirmed", "");
    if (!_cloudlessEnabled) {
      Util::FileUtils::WriteFile("/data/data/forceCloudless", "");
    } else {
      Util::FileUtils::DeleteFile("/data/data/forceCloudless");
    }

    isRestartRequired = true;

    return ScreenName::ConfigurationSubmenu3;
  };
  ADD_MENU_ITEM(Cloudless, backText, ConfigurationSubmenu3);
  ADD_MENU_ITEM_WITH_ACTION(Cloudless, confirmText, confirmToggleCloudless);

  // === Camera screen ===
  FaceInfoScreen::ScreenAction cameraEnterAction = [this]() {
    StreamCameraImages m;
    m.enable = true;
    RobotInterface::SendAnimToEngine(std::move(m));
    _animationStreamer->RedirectFaceImagesToDebugScreen(true);
  };
  auto cameraExitAction = [this]() {
    StreamCameraImages m;
    m.enable = false;
    RobotInterface::SendAnimToEngine(std::move(m));
    _animationStreamer->RedirectFaceImagesToDebugScreen(false);
  };
  SET_ENTER_ACTION(Camera, cameraEnterAction);
  SET_EXIT_ACTION(Camera, cameraExitAction);
  
  // === Mirror Mode ===
  // Engine requests this screen so it is assumed that Engine is already
  // set to send us images
  FaceInfoScreen::ScreenAction mirrorEnterAction = [this]() {
    _animationStreamer->RedirectFaceImagesToDebugScreen(true);
  };
  auto mirrorExitAction = [this]() {
    _animationStreamer->RedirectFaceImagesToDebugScreen(false);
  };
  SET_ENTER_ACTION(MirrorMode, mirrorEnterAction);
  SET_EXIT_ACTION(MirrorMode, mirrorExitAction);
  DISABLE_TIMEOUT(MirrorMode); // Let toggling the associated VisionMode handle turning this on/off
  
  // === AlexaPairing ===
  auto alexaEnterAction = [this]() {
    DrawAlexaFace();
  };
  SET_ENTER_ACTION(AlexaPairing,        alexaEnterAction);
  SET_ENTER_ACTION(AlexaPairingSuccess, alexaEnterAction);
  SET_ENTER_ACTION(AlexaPairingFailed,  alexaEnterAction);
  SET_ENTER_ACTION(AlexaPairingExpired, alexaEnterAction);
  DISABLE_TIMEOUT(AlexaPairing); // let the authorization process handle timeout
  SET_TIMEOUT(AlexaPairingSuccess, kAlexaTimeout_s, None);
  SET_TIMEOUT(AlexaPairingFailed,  kAlexaTimeout_s, None);
  SET_TIMEOUT(AlexaPairingExpired, kAlexaTimeout_s, None);
  
  // === Toggling mute ===
  auto toggleMuteEnterAction = [this]() {
    DrawMuteAnimation();
  };
  SET_ENTER_ACTION(ToggleMute, toggleMuteEnterAction);
  // TODO (VIC-11606): don't use timeout and instead wait for mute anim to end
  const bool muted = _context->GetMicDataSystem()->IsMicMuted();
  SET_TIMEOUT(ToggleMute, muted ? 8 : 6.5, None);
  
  // === AlexaNotification ===
  auto alexaNotification = [this]() {
    DrawAlexaNotification();
  };
  SET_ENTER_ACTION(AlexaNotification, alexaNotification);
  SET_TIMEOUT(AlexaNotification, kAlexaNotificationTimeout_s, None);
  
  // === Camera Motor Test ===
  // Add menu item to camera screen to start a test mode where the motors run back and forth
  // and camera images are streamed to the face
  ADD_MENU_ITEM(Camera, "TEST MODE", CameraMotorTest);
  SET_TIMEOUT(CameraMotorTest, 300.f, None);

  auto cameraMotorTestExitAction = [cameraExitAction]() {
    cameraExitAction();
    SendAnimToRobot(RobotInterface::StopAllMotors());
  };
  SET_ENTER_ACTION(CameraMotorTest, cameraEnterAction);
  SET_EXIT_ACTION(CameraMotorTest, cameraMotorTestExitAction);

  if(IsWhiskey())
  {
    // ToF screen 
    FaceInfoScreen::ScreenAction enterToFScreen = []() {
                                                    RobotInterface::SendRangeData msg;
                                                    msg.enable = true;
                                                    RobotInterface::SendAnimToEngine(std::move(msg));
                                                  };
    SET_ENTER_ACTION(ToF, enterToFScreen);

    // ToF screen 
    FaceInfoScreen::ScreenAction exitToFScreen = []() {
                                                   RobotInterface::SendRangeData msg;
                                                   msg.enable = false;
                                                   RobotInterface::SendAnimToEngine(std::move(msg));
                                                 };
    SET_EXIT_ACTION(ToF, exitToFScreen);
  }

  
  // Check if we booted in recovery mode
  // if (OSState::getInstance()->IsInRecoveryMode()) {
  //   LOG_WARNING("FaceInfoScreenManager.Init.RecoveryModeFileFound", "Going into recovery mode");
  //   SetScreen(ScreenName::Recovery);
  // } else {
    SetScreen(ScreenName::None);
  // }
}

FaceInfoScreen* FaceInfoScreenManager::GetScreen(ScreenName name)
{
  auto it = _screenMap.find(name);
  DEV_ASSERT(it != _screenMap.end(), "FaceInfoScreenManager.GetScreen.ScreenNotFound");

  return &(it->second);
}

void FaceInfoScreenManager::SetNetworkStatus(const CloudMic::ConnectionCode& code)
{
  _networkStatus = code;
  _testingNetwork = false;
  _redrawNetwork = true;
}

bool FaceInfoScreenManager::IsActivelyDrawingToScreen() const
{
  switch(GetCurrScreenName()) {
    case ScreenName::None:
    case ScreenName::Pairing:
    case ScreenName::ToggleMute:
    case ScreenName::AlexaNotification:
    case ScreenName::SelfTestRunning:
      return false;
    default:
      return true;
  }
}

void FaceInfoScreenManager::SetShouldDrawFAC(bool draw)
{
  // TODO(Al): Remove once BC is written to persistent storage and it is easy to revert robots
  // to factory firmware to rerun them through playpen
  if(!FACTORY_TEST)
  {
    return;
  }

  // bool changed = (_drawFAC != draw);
  _drawFAC = draw;

  // if(changed && GetCurrScreenName() != ScreenName::Recovery)
  // {
  //   if(draw)
  //   {
  //     SetScreen(ScreenName::FAC);
  //   }
  //   else
  //   {
  //     SetScreen(ScreenName::None);
  //   }
  // }
}

// Returns true if the screen is of the type during which the lift should be disabled
// and engine behaviors disabled.
bool FaceInfoScreenManager::IsDebugScreen(ScreenName screen) const
{
  switch(screen) {
    case ScreenName::None:
    case ScreenName::FAC:
    case ScreenName::CustomText:
      return false;
    default:
      return true;
  }
}

void FaceInfoScreenManager::SetScreen(ScreenName screen)
{
  bool prevScreenIsDebug = false;
  bool prevScreenNeedsWait = false;
  bool prevScreenWasMute = false;

  // Call ExitScreen
  // _currScreen may be null on the first call of this function
  if (_currScreen != nullptr) {
    if (screen == GetCurrScreenName()) {
      return;
    }
    _currScreen->ExitScreen();
    prevScreenIsDebug = IsDebugScreen(GetCurrScreenName());
    prevScreenNeedsWait = ScreenNeedsWait(GetCurrScreenName());
    prevScreenWasMute = GetCurrScreenName() == ScreenName::ToggleMute;
  }

  _currScreen = GetScreen(screen);

  // If currScreen is null now, you probably haven't called Init yet!
  DEV_ASSERT(_currScreen != nullptr, "FaceInfoScreenManager.SetScreen.NullCurrScreen");

  // Special handling for FAC screen to takeover None screen
  if(_drawFAC && GetCurrScreenName() == ScreenName::None)
  {
    _currScreen = GetScreen(ScreenName::FAC);
  }

  // Tell engine if the screen changes so behaviors can be appropriately enabled/disabled
  bool currScreenIsDebug = IsDebugScreen(GetCurrScreenName());
  bool currScreenNeedsWait = ScreenNeedsWait(GetCurrScreenName());
  if ((currScreenIsDebug != prevScreenIsDebug) || (currScreenNeedsWait != prevScreenNeedsWait)) {
    DebugScreenMode msg;
    msg.isDebug = currScreenIsDebug;
    msg.needsWait = currScreenNeedsWait;
    // leaving the mute screen via single press may coincide with the start of a wake word trigger, so don't clear it
    msg.fromMute = prevScreenWasMute;
    RobotInterface::SendAnimToEngine(std::move(msg));
  }

#ifndef SIMULATOR
  // Enable/Disable lift
  RobotInterface::EnableMotorPower msg;
  msg.motorID = MotorID::MOTOR_LIFT;
  msg.enable = (!currScreenIsDebug ||
                GetCurrScreenName() == ScreenName::CameraMotorTest ||
                GetCurrScreenName() == ScreenName::SelfTestRunning);
  SendAnimToRobot(std::move(msg));
#endif

  _scratchDrawingImg->FillWith(0);
  DrawScratch();

  LOG_INFO("FaceInfoScreenManager.SetScreen.EnteringScreen", "%u", static_cast<uint8_t>(GetCurrScreenName()));
  _currScreen->EnterScreen();

  if(!IsAlexaScreen(GetCurrScreenName())) {
    // when exiting alexa screens (say, into pairing), cancel any pending alexa authorization
    auto* alexa = _context->GetAlexa();
    if (alexa != nullptr) {
      alexa->CancelPendingAlexaAuth("LEFT_CODE_SCREEN");
    }
  }

  ResetObservedHeadAndLiftAngles();

  // Clear menu navigation triggers
  _headTriggerReady = false;
  _liftTriggerReady = false;
  _wheelMovingForwardsCount = 0;
  _wheelMovingBackwardsCount = 0;

}

void FaceInfoScreenManager::DrawFAC()
{
  DrawTextOnScreen({"FAC"},
                   NamedColors::BLACK,
                   (Factory::GetEMR()->fields.PLAYPEN_PASSED_FLAG ? 
		    NamedColors::GREEN : NamedColors::RED),
                   { 0, FACE_DISPLAY_HEIGHT-10 },
                   10,
                   3.f);
}

void FaceInfoScreenManager::UpdateFAC()
{
  static bool prevPlaypenPassedFlag = Factory::GetEMR()->fields.PLAYPEN_PASSED_FLAG;
  const bool curPlaypenPassedFlag = Factory::GetEMR()->fields.PLAYPEN_PASSED_FLAG;

  if(curPlaypenPassedFlag != prevPlaypenPassedFlag)
  {
    DrawFAC();
  }
  
  prevPlaypenPassedFlag = curPlaypenPassedFlag;
}
  
void FaceInfoScreenManager::DrawCameraImage(const Vision::ImageRGB565& img)
{
  if (GetCurrScreenName() != ScreenName::Camera &&
      GetCurrScreenName() != ScreenName::CameraMotorTest &&
      GetCurrScreenName() != ScreenName::MirrorMode) {
    return;
  }

  _scratchDrawingImg->SetFromImageRGB565(img);
  DrawScratch();
}

void FaceInfoScreenManager::DrawConfidenceClock(
  const RobotInterface::MicDirection& micData,
  float bufferFullPercent,
  uint32_t secondsRemaining,
  bool triggerRecognized)
{
  // since we're always sending this data to the server, let's compute the max confidence
  // values each time and send the pre-computed values to the web server so that if any
  // of these default values change the server gets them too

  const auto& confList = micData.confidenceList;
  const auto& winningIndex = micData.direction;
  auto maxCurConf = (float)micData.confidence;
  for (int i=0; i<12; ++i)
  {
    if (maxCurConf < confList[i])
    {
      maxCurConf = confList[i];
    }
  }

  // Calculate the current scale for the bars to use, based on filtered and current confidence levels
  constexpr float filteredConfScale = 2.0f;
  constexpr float confMaxDefault = 1000.f;
  static auto filteredConf = confMaxDefault;
  filteredConf = ((0.98f * filteredConf) + (0.02f * maxCurConf));
  auto maxConf = filteredConf * filteredConfScale;
  if (maxConf < maxCurConf)
  {
    maxConf = maxCurConf;
  }
  if (maxConf < confMaxDefault)
  {
    maxConf = confMaxDefault;
  }

  // pre-calc the delay time as well for use in both web server and face debug ...
  const auto maxDelayTime_ms = (float) MicData::kRawAudioPerBuffer_ms;
  const auto delayTime_ms = (int) (maxDelayTime_ms * bufferFullPercent);


  if (nullptr != _webService)
  {
    using namespace std::chrono;

    static const std::string kWebVizModuleName = "micdata";
    if (_webService->IsWebVizClientSubscribed(kWebVizModuleName))
    {
      // if we send this data every tick, we crash the robot;
      // only send the web data every X seconds
      static double nextWebServerUpdateTime = 0.0;
      const double currentTime = BaseStationTimer::getInstance()->GetCurrentTimeInSecondsDouble();
      if (currentTime > nextWebServerUpdateTime)
      {
        nextWebServerUpdateTime = currentTime + 0.1;
        
        Json::Value webData;
        webData["time"] = currentTime;
        webData["confidence"] = micData.confidence;
        webData["activeState"] = micData.activeState;
        // 'direction' is the strongest direction, whereas 'selectedDirection' is what's being used (locked-in)
        webData["direction"] = micData.direction;
        webData["selectedDirection"] = micData.selectedDirection;
        webData["maxConfidence"] = maxConf;
        webData["triggerDetected"] = triggerRecognized;
        webData["delayTime"] = delayTime_ms;
        webData["latestPowerValue"] = (double)micData.latestPowerValue;
        webData["latestNoiseFloor"] = (double)micData.latestNoiseFloor;
        
        Json::Value& directionValues = webData["directions"];
        for ( float confidence : micData.confidenceList )
        {
          directionValues.append(confidence);
        }
        
        // Beat Detection stuff
        Json::Value& beatInfo = webData["beatDetector"];
        const auto& latestBeat = _context->GetMicDataSystem()->GetLatestBeatInfo();
        beatInfo["confidence"] = latestBeat.confidence;
        beatInfo["tempo_bpm"] = latestBeat.tempo_bpm;
        
        _webService->SendToWebViz( kWebVizModuleName, webData );
      }
    }
  }

  if (secondsRemaining > 0)
  {
    const auto drawText = std::string(" ") + std::to_string(secondsRemaining);

    RobotInterface::DrawTextOnScreen drawTextData{};
    drawTextData.drawNow = true;
    drawTextData.textColor.r = NamedColors::WHITE.r();
    drawTextData.textColor.g = NamedColors::WHITE.g();
    drawTextData.textColor.b = NamedColors::WHITE.b();
    drawTextData.bgColor.r = NamedColors::BLACK.r();
    drawTextData.bgColor.g = NamedColors::BLACK.g();
    drawTextData.bgColor.b = NamedColors::BLACK.b();
    std::copy(drawText.c_str(), drawText.c_str() + drawText.length(), &(drawTextData.text[0]));
    drawTextData.text[drawText.length()] = '\0';
    drawTextData.text_length = drawText.length();

    SET_TIMEOUT(CustomText, (1.f + (float)secondsRemaining), None);
    SetCustomText(drawTextData);

    return;
  }

  if (GetCurrScreenName() != ScreenName::MicDirectionClock)
  {
    return;
  }

  DEV_ASSERT(_scratchDrawingImg != nullptr, "FaceInfoScreenManager::DrawConfidenceClock.InvalidScratchImage");
  Vision::ImageRGB565& drawImg = *_scratchDrawingImg;
  const auto& clearColor = NamedColors::BLACK;
  drawImg.FillWith( {clearColor.r(), clearColor.g(), clearColor.b()} );

  const Point2i center_px = { FACE_DISPLAY_WIDTH / 2, FACE_DISPLAY_HEIGHT / 2 };
  int circleRadius_px = IsXray() ? 32 : 40;
  constexpr int innerRadius_px = 5;
  int maxBarLen_px = circleRadius_px - innerRadius_px - 4;
  constexpr int barWidth_px = 3;
  constexpr float angleFactorA = 0.866f; // cos(30 degrees)
  constexpr float angleFactorB = 0.5f; // sin(30 degrees)
  constexpr int innerRadA_px = (int) (angleFactorA * (float)innerRadius_px); // 3
  constexpr int innerRadB_px = (int) (angleFactorB * (float)innerRadius_px); // 2
  constexpr int barWidthA_px = (int) (angleFactorA * (float)barWidth_px * 0.5f); // 1
  constexpr int barWidthB_px = (int) (angleFactorB * (float)barWidth_px * 0.5f); // 0
  constexpr int halfBarWidth_px = (int) ((float)barWidth_px * 0.5f);

  // Multiplying factors (cos/sin) for the clock directions.
  // NOTE: Needs to have the 13th value so the unknown direction dot can display properly
  static const std::array<Point2f, 13> barLenFactor =
  {{
    {0.f, 1.f}, // 12 o'clock - in front of robot so point down
    {-angleFactorB, angleFactorA}, // 1 o'clock
    {-angleFactorA, angleFactorB}, // 2 o'clock
    {-1.f, 0.f}, // 3 o'clock
    {-angleFactorA, -angleFactorB}, // 4 o'clock
    {-angleFactorB, -angleFactorA}, // 5 o'clock
    {0.f, -1.f}, // 6 o'clock - behind robot so point up
    {angleFactorB, -angleFactorA}, // 7 o'clock
    {angleFactorA, -angleFactorB}, // 8 o'clock
    {1.f, 0.f}, // 9 o'clock
    {angleFactorA, angleFactorB}, // 10 o'clock
    {angleFactorB, angleFactorA}, // 11 o'clock
    {0.f, 0.f} // Unknown direction
  }};

  // Precalculated offsets for the center of the base of each of the direction bars,
  // to be added to the center point of the clock
  static const std::array<Point2i, 12> barBaseOffset =
  {{
    {0, innerRadius_px}, // 12 o'clock - in front of robot, point down
    {-innerRadB_px, innerRadA_px}, // 1 o'clock
    {-innerRadA_px, innerRadB_px}, // 2 o'clock
    {-innerRadius_px, 0}, // 3 o'clock
    {-innerRadA_px, -innerRadB_px}, // 4 o'clock
    {-innerRadB_px, -innerRadA_px}, // 5 o'clock
    {0, -innerRadius_px}, // 6 o'clock - behind robot, point up
    {innerRadB_px, -innerRadA_px}, // 7 o'clock
    {innerRadA_px, -innerRadB_px}, // 8 o'clock
    {innerRadius_px, 0}, // 9 o'clock
    {innerRadA_px, innerRadB_px}, // 10 o'clock
    {innerRadB_px, innerRadA_px} // 11 o'clock
  }};

  // Precalculated offsets for the lower left and lower right points of the direction bars
  // (relative to a bar pointing at 12 o'clock on the drawn face, aka 6 o'clock relative to victor).
  static const std::array<std::array<Point2i, 2>, 12> barWidthFactor =
  {{
    {{{halfBarWidth_px, 0}, {-halfBarWidth_px, 0}}},// 12 o'clock -  point down
    {{{barWidthA_px, barWidthB_px}, {-barWidthA_px, -barWidthB_px}}}, // 1 o'clock
    {{{barWidthB_px, barWidthA_px}, {-barWidthB_px, -barWidthA_px}}}, // 2 o'clock
    {{{0, halfBarWidth_px}, {0, -halfBarWidth_px}}}, // 3 o'clock - point left
    {{{-barWidthB_px, barWidthA_px}, {barWidthB_px, -barWidthA_px}}}, // 4 o'clock
    {{{-barWidthA_px, barWidthB_px}, {barWidthA_px, -barWidthB_px}}}, // 5 o'clock
    {{{-halfBarWidth_px, 0}, {halfBarWidth_px, 0}}}, // 6 o'clock - point up
    {{{-barWidthA_px, -barWidthB_px}, {barWidthA_px, barWidthB_px}}}, // 7 o'clock
    {{{-barWidthB_px, -barWidthA_px}, {barWidthB_px, barWidthA_px}}}, // 8 o'clock
    {{{0, -halfBarWidth_px}, {0, halfBarWidth_px}}}, // 9 o'clock - point right
    {{{barWidthB_px, -barWidthA_px}, {-barWidthB_px, barWidthA_px}}}, // 10 o'clock
    {{{barWidthA_px, -barWidthB_px}, {-barWidthA_px, barWidthB_px}}} // 11 o'clock
  }};

  // Draw the outer circle
  drawImg.DrawCircle({(float)center_px.x(), (float)center_px.y()}, NamedColors::BLUE, circleRadius_px, 2);

  // Draw each of the clock directions
  for (int i=0; i<12; ++i)
  {
    const auto baseX = center_px.x() + barBaseOffset[i].x();
    const auto baseY = center_px.y() + barBaseOffset[i].y();
    const auto dirLen = confList[i] / maxConf * (float)maxBarLen_px;
    const auto lenX = (int) (barLenFactor[i].x() * (float)dirLen);
    const auto lenY = (int) (barLenFactor[i].y() * (float)dirLen);

    drawImg.DrawFilledConvexPolygon({
      {baseX + barWidthFactor[i][0].x(), baseY + barWidthFactor[i][0].y()},
      {baseX + barWidthFactor[i][0].x() + lenX, baseY + barWidthFactor[i][0].y() + lenY},
      {baseX + barWidthFactor[i][1].x() + lenX, baseY + barWidthFactor[i][1].y() + lenY},
      {baseX + barWidthFactor[i][1].x(), baseY + barWidthFactor[i][1].y()}
      },
      NamedColors::BLUE);
  }

  // Draw the circle indicating the current dominant direction
  drawImg.DrawFilledCircle({
    (float) (center_px.x() + (int)(barLenFactor[winningIndex].x() * (float)(circleRadius_px + 1.f))),
    (float) (center_px.y() + (int)(barLenFactor[winningIndex].y() * (float)(circleRadius_px + 1.f)))
    }, NamedColors::RED, 5);


  // If we have an active state flag set, draw a blue circle for it
  constexpr int activeCircleRad_px = 10;
  if (micData.activeState != 0)
  {
    drawImg.DrawFilledCircle({
      (float) FACE_DISPLAY_WIDTH - activeCircleRad_px,
      (float) FACE_DISPLAY_HEIGHT - activeCircleRad_px
      }, NamedColors::BLUE, activeCircleRad_px);
  }

  // Display the trigger recognized symbol if needed
  constexpr int triggerDispWidth_px = 15;
  constexpr int triggerDispHeight = 16;
  constexpr int triggerOffsetFromActiveCircle_px = 20;
  if (triggerRecognized)
  {
    drawImg.DrawFilledConvexPolygon({
      {FACE_DISPLAY_WIDTH - triggerDispWidth_px,
        FACE_DISPLAY_HEIGHT - activeCircleRad_px*2 - triggerOffsetFromActiveCircle_px},
      {FACE_DISPLAY_WIDTH - triggerDispWidth_px,
        FACE_DISPLAY_HEIGHT - activeCircleRad_px*2 - triggerOffsetFromActiveCircle_px + triggerDispHeight},
      {FACE_DISPLAY_WIDTH,
        FACE_DISPLAY_HEIGHT - activeCircleRad_px*2 - triggerOffsetFromActiveCircle_px + triggerDispHeight/2}
      },
      NamedColors::GREEN);
  }

  constexpr int endOfBarHeight_px = 20;
  constexpr int endOfBarWidth_px = 5;

  constexpr int buffFullBarHeight_px = endOfBarHeight_px / 2;
  constexpr int buffFullBarWidth_px = 52;
  bufferFullPercent = CLIP(bufferFullPercent, 0.0f, 1.0f);

  // Draw the end-of-bar line
  drawImg.DrawFilledConvexPolygon({
    {buffFullBarWidth_px, FACE_DISPLAY_HEIGHT - endOfBarHeight_px},
    {buffFullBarWidth_px, FACE_DISPLAY_HEIGHT},
    {buffFullBarWidth_px + endOfBarWidth_px, FACE_DISPLAY_HEIGHT},
    {buffFullBarWidth_px + endOfBarWidth_px, FACE_DISPLAY_HEIGHT - endOfBarHeight_px}
    },
    NamedColors::RED);

  // Draw the bar showing the mic data buffer fullness
  drawImg.DrawFilledConvexPolygon({
    {0, FACE_DISPLAY_HEIGHT - endOfBarHeight_px + buffFullBarHeight_px / 2},
    {0, FACE_DISPLAY_HEIGHT - buffFullBarHeight_px / 2},
    {(int) (bufferFullPercent * (float) buffFullBarWidth_px), FACE_DISPLAY_HEIGHT - buffFullBarHeight_px / 2},
    {(int) (bufferFullPercent * (float) buffFullBarWidth_px), FACE_DISPLAY_HEIGHT - endOfBarHeight_px + buffFullBarHeight_px / 2}
    },
    NamedColors::RED);

  const std::string confidenceString = std::to_string(micData.confidence);
  drawImg.DrawText( {0.0f, 10.0f}, confidenceString, NamedColors::WHITE, 0.5f );

  // Also draw the delay time in milliseconds
  // Copied from kRawAudioPerBuffer_ms in micDataProcessor.h
  // and doubled for 2 buffers
  const auto delayStr = std::to_string(delayTime_ms);
  const Point2f textLoc = {0.f, FACE_DISPLAY_HEIGHT - endOfBarHeight_px};
  static const auto textScale = 0.5f;
  _scratchDrawingImg->DrawText(textLoc,
                               delayStr,
                               NamedColors::WHITE,
                               textScale);

  // Draw the debug page number
  DrawScratch();
}

void FaceInfoScreenManager::CheckForButtonEvent(const bool buttonPressed, 
                                                bool& buttonPressedEvent,
                                                bool& buttonReleasedEvent,
                                                bool& singlePressDetected, 
                                                bool& doublePressDetected)
{
  static u32  lastPressTime_ms   = 0;
  static bool singlePressPending = false;
  static bool doublePressPending = false;
  static bool buttonWasPressed   = false;

  // Whether or not the shutdown message was already sent
  static bool shutdownSent       = false;

  buttonPressedEvent  = !buttonWasPressed && buttonPressed;
  buttonReleasedEvent = buttonWasPressed && !buttonPressed;
  buttonWasPressed = buttonPressed;
  singlePressDetected = false;
  doublePressDetected = false;

  // The maximum amount of time allowed between button releases
  // to register as a double press
  static const u32 kDoublePressWindow_ms   = 400;

  const u32  curTime_ms         = BaseStationTimer::getInstance()->GetCurrentTimeStamp();
  const bool mightBeDoublePress = (lastPressTime_ms > 0) && (curTime_ms - lastPressTime_ms < kDoublePressWindow_ms);

  if (buttonPressedEvent) {
    if (mightBeDoublePress) {
      lastPressTime_ms = 0;
      doublePressPending = true;
    } else {
      lastPressTime_ms = curTime_ms;
    }
    singlePressPending = false;
  } else if (buttonReleasedEvent) {
    if (lastPressTime_ms > 0) {
      singlePressPending = true;
    } else if (doublePressPending) {
      doublePressPending = false;
      doublePressDetected = true;
    }
    shutdownSent = false;
  } else if (singlePressPending && !mightBeDoublePress) {
    lastPressTime_ms = 0;
    singlePressPending = false;
    singlePressDetected = true;
  }

  // Check if button was held down long enough for shutdown animation to start
  const bool shouldTriggerShutdown = buttonPressed && 
                                     (lastPressTime_ms > 0) && 
                                     (curTime_ms - lastPressTime_ms > kButtonPressDurationForShutdown_ms) &&
                                     (GetCurrScreenName() == ScreenName::None);
  if (shouldTriggerShutdown && !shutdownSent) {
    LOG_INFO("FaceInfoScreenManager.CheckForButtonEvent.StartShutdownAnim", "");
    RobotInterface::SendAnimToEngine(StartShutdownAnim());
    lastPressTime_ms    = 0;
    singlePressPending  = false;
    singlePressDetected = false;
    doublePressPending  = false;
    doublePressDetected = false;
    shutdownSent        = true;
  }

#if ANKI_DEV_CHEATS
  if( kFakeButtonPressType == 1 ) { // single press
    singlePressDetected = true;
    kFakeButtonPressType = 0;
  } else if( kFakeButtonPressType == 2 ) { // double press
    doublePressDetected = true;
    kFakeButtonPressType = 0;
  }
#endif
}

void FaceInfoScreenManager::ResetObservedHeadAndLiftAngles()
{
  _liftLowestAngle_rad = std::numeric_limits<f32>::max();
  _liftHighestAngle_rad = std::numeric_limits<f32>::lowest();

  _headLowestAngle_rad = std::numeric_limits<f32>::max();
  _headHighestAngle_rad = std::numeric_limits<f32>::lowest();
}

void FaceInfoScreenManager::ProcessMenuNavigation(const RobotState& state)
{
  const bool buttonIsPressed = static_cast<bool>(state.status & (uint32_t)RobotStatusFlag::IS_BUTTON_PRESSED);
  bool buttonPressedEvent;
  bool buttonReleasedEvent;
  bool singlePressDetected;
  bool doublePressDetected;
  CheckForButtonEvent(buttonIsPressed, 
                      buttonPressedEvent, 
                      buttonReleasedEvent, 
                      singlePressDetected, 
                      doublePressDetected);

  const bool isOnCharger = static_cast<bool>(state.status & (uint32_t)RobotStatusFlag::IS_ON_CHARGER);

  const ScreenName currScreenName = GetCurrScreenName();

  if (singlePressDetected) {
    if (IsAlexaScreen(currScreenName)) {
      // Single press should exit any uncompleted alexa authorization
      Alexa* alexa = _context->GetAlexa();
      if( alexa != nullptr ) {
        alexa->CancelPendingAlexaAuth("BUTTON_PRESS");
      }
      EnableAlexaScreen(ScreenName::None,"","");
    } else if (currScreenName == ScreenName::None) {
      // Fake trigger word on single press
      LOG_INFO("FaceInfoScreenManager.ProcessMenuNavigation.GotSinglePress", "Triggering wake word");
      _context->GetMicDataSystem()->FakeTriggerWordDetection();
    }
  }

  // Check for conditions to enter BLE pairing mode
  if (doublePressDetected && 
      isOnCharger &&
      // Only enter pairing from these three screens which include
      // screens that are normally active during playpen test
      CanEnterPairingFromScreen(currScreenName)) {
    LOG_INFO("FaceInfoScreenManager.ProcessMenuNavigation.GotDoublePress", "Entering pairing");
    RobotInterface::SendAnimToEngine(SwitchboardInterface::EnterPairing());

    if (FORCE_TRANSITION_TO_PAIRING) {
      LOG_WARNING("FaceInfoScreenManager.ProcessMenuNavigation.ForcedPairing",
                  "Remove FORCE_TRANSITION_TO_PAIRING when switchboard is working");
      SetScreen(ScreenName::Pairing);
      SwitchboardInterface::SetConnectionStatus connMsg;
      connMsg.status = SwitchboardInterface::ConnectionStatus::SHOW_PRE_PIN;
      UpdateConnectionFlow(std::move(connMsg), _animationStreamer, _context);
    }
  }
  else if(doublePressDetected &&
          !isOnCharger && // while user-facing instructions may say "pick up the robot and double press," it's really just off charger
          _engineLoaded &&
          CanEnterPairingFromScreen(currScreenName))
  {
    ToggleMute("DOUBLE_PRESS");
  }

  // Check for button press to go to next debug screen
  if (buttonReleasedEvent) {
    if (currScreenName == ScreenName::ConfigurationSubmenu) {
      SetScreen(ScreenName::ConfigurationSubmenu2);
    } else if (currScreenName == ScreenName::ConfigurationSubmenu2) {
      SetScreen(ScreenName::ConfigurationSubmenu3);
    } else if (currScreenName == ScreenName::ConfigurationSubmenu3) {
      SetScreen(ScreenName::ConfigurationSubmenu);
    } else if (_debugInfoScreensUnlocked &&
        (currScreenName != ScreenName::None &&
          currScreenName != ScreenName::FAC &&
          currScreenName != ScreenName::Pairing)) {
      SetScreen(_currScreen->GetButtonGotoScreen());
    }
  }

  // Check for screen timeout
  if (_currScreen->IsTimedOut()) {
    SetScreen(_currScreen->GetTimeoutScreen());
  }


  if (_currScreen->HasMenu()) {

    // Process wheel motion for moving the menu select cursor.
    // NOTE: Due to lack of quadrature encoding on the wheels
    //       when they are not actively powered the reported speed
    //       of the wheels when moved manually have a fixed sign.
    //       Consequently, moving the left wheel in any direction
    //       moves the menu cursor down and moving the right wheel
    //       in any direction moves it up.
    const auto lWheelSpeed = std::fabsf(state.lwheel_speed_mmps);
    const auto rWheelSpeed = std::fabsf(state.rwheel_speed_mmps);
    if (rWheelSpeed > kWheelMotionThresh_mmps) {

      ++_wheelMovingForwardsCount;
      _wheelMovingBackwardsCount = 0;

      if (_wheelMovingForwardsCount == kMenuCursorMoveCountThresh) {
        // Move menu cursor up
        _currScreen->MoveMenuCursorUp();
        DrawScratch();
      }

    } else if (lWheelSpeed > kWheelMotionThresh_mmps) {

      ++_wheelMovingBackwardsCount;
      _wheelMovingForwardsCount = 0;

      if (_wheelMovingBackwardsCount == kMenuCursorMoveCountThresh) {
        // Move menu cursor down
        _currScreen->MoveMenuCursorDown();
        DrawScratch();
      }
    }
    else {
      _wheelMovingForwardsCount = 0;
      _wheelMovingBackwardsCount = 0;
    }
  }

  if (_currScreen->HasMenu() || currScreenName == ScreenName::Pairing) {
    // Process lift motion for confirming current menu selection

    // Update min/max lift angles and the current range observed
    const auto liftAngle = state.liftAngle;
    if (liftAngle > _liftHighestAngle_rad) {
      _liftHighestAngle_rad = liftAngle;
    }
    if (liftAngle < _liftLowestAngle_rad) {
      _liftLowestAngle_rad = liftAngle;
    }
    const float liftRange_rad = _liftHighestAngle_rad - _liftLowestAngle_rad;

    if (!_liftTriggerReady && (liftRange_rad > kMenuLiftRange_rad)) {
      _liftTriggerReady = true;
    } else if (_liftTriggerReady && 
               (Util::Abs(liftAngle - _liftLowestAngle_rad) < kMenuAngularTriggerThresh_rad)) {
      // Menu item confirmed. Go to next screen.
      _liftTriggerReady = false;

      if (_currScreen->HasMenu()) {
        SetScreen(_currScreen->ConfirmMenuItemAndGetNextScreen());
      } else if (GetCurrScreenName() == ScreenName::Pairing) {
        LOG_INFO("FaceInfoScreenManager.ProcessMenuNavigation.ExitPairing", "Going to Customer Service Main from Pairing");
        RobotInterface::SendAnimToEngine(SwitchboardInterface::ExitPairing());
        SetScreen(ScreenName::Main);

        // DAS msg for entering customer care screen
        // Note: The debug info screens will only be reported unlocked here if they 
        //       were unlocked the previous time the customer care screen was entered.
        DASMSG(robot_cc_screen_enter, "robot.cc_screen_enter", "Entered customer care screen");
        DASMSG_SET(i1, _debugInfoScreensUnlocked ? 1 : 0, "Debug info screens unlocked");
        DASMSG_SEND();
      }
    }
  }
  else
  {
    _liftTriggerReady = false;
  }

  // Process head motion for going from Main screen to "hidden" debug info screens
  if (currScreenName == ScreenName::Main) {

    // Update min/max head angles and the current range observed
    const auto headAngle = state.headAngle;
    if (headAngle > _headHighestAngle_rad) {
      _headHighestAngle_rad = headAngle;
    }
    if (headAngle < _headLowestAngle_rad) {
      _headLowestAngle_rad = headAngle;
    }
    const float headRange_rad = _headHighestAngle_rad - _headLowestAngle_rad;

    if (!_headTriggerReady && (headRange_rad > kMenuHeadRange_rad)) {
      _headTriggerReady = true;
    } else if (_headTriggerReady && 
               (Util::Abs(headAngle - _headLowestAngle_rad) < kMenuAngularTriggerThresh_rad)) {
      // Menu item confirmed. Go to first debug info screen
      _headTriggerReady = false;
      _debugInfoScreensUnlocked = true;
      LOG_INFO("FaceInfoScreenManager.ProcessMenuNavigation.DebugScreensUnlocked", "");
      DrawScratch();
    }
  }

}


ScreenName FaceInfoScreenManager::GetCurrScreenName() const
{
  return _currScreen->GetName();
}

void FaceInfoScreenManager::Update(const RobotState& state)
{
  _context->GetBackpackLightComponent()->UpdateRobotState(state);
  ProcessMenuNavigation(state);

  const auto currScreenName = GetCurrScreenName();

  switch(currScreenName) {
    case ScreenName::Main:
    {
      static float lastTime = 0;
      const float now = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
      if ( (now - lastTime) > kIPCheckPeriod_sec ) {
        lastTime = now;
        DrawMain();
      }
      break; 
    }
    case ScreenName::Network:
    {
      static float lastTime = 0;
      const float now = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
      if (_redrawNetwork) {
        _redrawNetwork = false;
        DrawNetwork();
      } 

      if ( !FACTORY_TEST && ((now - lastTime) > kIPCheckPeriod_sec) ) {
        LOG_INFO("FaceInfoScreenManager.Update.CheckingConnectivity", "");  
        _context->GetMicDataSystem()->RequestConnectionStatus();   
        _testingNetwork = true;  
        lastTime = now;
      }
      break; 
    }
    case ScreenName::SensorInfo:
      DrawSensorInfo(state);
      break;
    case ScreenName::IMUInfo:
      DrawIMUInfo(state);
      break;
    case ScreenName::MotorInfo:
      DrawMotorInfo(state);
      break;
    case ScreenName::CustomText:
      DrawCustomText();
      break;
    case ScreenName::FAC:
      UpdateFAC();
      break;
    case ScreenName::CameraMotorTest:
      UpdateCameraTestMode(state.timestamp);
      break;
    case ScreenName::BuildInfo:
      DrawBuildInfo();
      break;
    case ScreenName::ServerInformation:
    {
      static float lastTime = 0;
      const float now = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
      if (_redrawNetwork) {
        _redrawNetwork = false;
        auto t1 = std::thread([](){ _hasAuthAccess  = HasAuthAccess(); });
        auto t2 = std::thread([](){ _hasOTAAccess  = HasOTAAccess(); });
        t1.join();
        t2.join();
        DrawServerInfo();
      }

      if ( !FACTORY_TEST && ((now - lastTime) > kIPCheckPeriod_sec) ) {
        LOG_INFO("FaceInfoScreenManager.Update.CheckingConnectivity", "");
        _context->GetMicDataSystem()->RequestConnectionStatus();
        _testingNetwork = true;
        lastTime = now;
      }
      break;
    }
    default:
      // Other screens are either updated once when SetScreen() is called
      // or updated by their own draw functions that are called externally
      break;
  }
}

void FaceInfoScreenManager::DrawMain()
{
  auto *osstate = OSState::getInstance();

  std::string esn = osstate->GetSerialNumberAsString();
  if (esn.empty())
  {
    esn = "NO ESN!";
  }

  std::transform(esn.begin(), esn.end(), esn.begin(),
    [](unsigned char c){ return std::tolower(c); });

  #ifdef STANDALONE_SIM
    esn = "NO ESN!";
  #endif

  std::string botname = "Vector";
  if (namedRobot()) {
    if (Util::FileUtils::FileExists("/data/data/customBotName")) {
      botname = Util::FileUtils::ReadFile("/data/data/customBotName");
    } else if (Util::FileUtils::FileExists("/data/data/rebuild/customBotName")) {
      botname = Util::FileUtils::ReadFile("/data/data/rebuild/customBotName");
    }
  }

  const std::string name = "BOT: " + botname;

  const std::string serialNo = "ESN: " + esn;

  const std::string hwVer    = "HW: "   + std::to_string(IsXray() ? 8 : Factory::GetEMR()->fields.HW_VER);

  const std::string osProject    = "OS: " + OSProject;

  // osVer will be sha if deployed build
  std::string osVer = isDeployed() ? "SHA: "  + osstate->GetBuildSha() : "VER: " + osstate->GetOSBuildVersion();

  std::string ip             = osstate->GetIPAddress();

  if (ip.empty()) {
    ip = "NOT CONNECTED";
  }

  if (isRestartRequired) {
    (void)system("curl 'http://localhost:8080/api/extra/restartvic' &");
    SetScreen(ScreenName::Reloading);
  } else {
    // ESN/serialNo and the HW version are drawn on the same line with serialNo default left aligned and
    // HW version right aligned.
    ColoredTextLines lines = {{ {name},  {hwVer, NamedColors::WHITE, false} },
                              {serialNo},
                              {osProject},
                              {osVer},
                              { {"IP: "}, {ip, (osstate->IsValidIPAddress(ip) ? NamedColors::GREEN : NamedColors::RED)} },
                            };

    DrawTextOnScreen(lines);
  }
}

void FaceInfoScreenManager::DrawNetwork()
{
  auto osstate = OSState::getInstance();
  const std::string ble      = "BLE ID: " + osstate->GetRobotName();
  const std::string mac      = "MAC: "  + osstate->GetMACAddress();
  const std::string ssid     = "SSID: " + osstate->GetSSID(true);

  std::string ip             = osstate->GetIPAddress();
  if (ip.empty()) {
    ip = "NOT CONNECTED";
  }

  std::tm timeObj;
  char timeFormat[50];
  const bool gotTime = WallTime::getInstance()->GetUTCTime(timeObj);
  
  strftime(timeFormat, 50, "%F %R UTC", &timeObj);
  const std::string currTime = gotTime ? timeFormat : "NO CLOCK";

#if !FACTORY_TEST
  const ColoredText reachable("REACHABLE", NamedColors::GREEN);
  const ColoredText unreachable("UNREACHABLE", NamedColors::RED);

  auto getStatusString = [](const auto& status) {
    switch (status) {
      case CloudMic::ConnectionCode::Available:   { return ColoredText("CONNECTED",    NamedColors::GREEN); }
      case CloudMic::ConnectionCode::Connectivity:{ return ColoredText("ANKI2 DOWN",   NamedColors::RED); }
      case CloudMic::ConnectionCode::Tls:         { return ColoredText("CERT BAD",     NamedColors::RED); }
      case CloudMic::ConnectionCode::Auth:        { return ColoredText("VC DOWN",      NamedColors::RED); }
      case CloudMic::ConnectionCode::Bandwidth:   { return ColoredText("BANDWIDTH",    NamedColors::RED); }
      default:                                    { return ColoredText("CHECKING...",  NamedColors::BLUE); }
    }
  };

#endif

  ColoredTextLines lines = { {ble},
                             {mac},
                             {ssid},
#if FACTORY_TEST
                             {"IP: " + ip},
#else
                            // TODO: re-enable after security team has confirmed showing email is allowed
                            //  { {"EMAIL: "}, {"dummy...@a...com"} },
                             { {"IP: "}, {ip, (osstate->IsValidIPAddress(ip) ? NamedColors::GREEN : NamedColors::RED)} },
                             {},
                             { {currTime} },
                             { {"SERVER: "}, _testingNetwork ? ColoredText("CHECKING...", NamedColors::BLUE) : getStatusString(_networkStatus) }
                           };
#endif
  DrawTextOnScreen(lines);
}

void FaceInfoScreenManager::DrawServerInfo()
{ 
  std::string servConf;
  Json::Reader reader;
  Json::Value config;
  
  std::string jsonContents = Anki::Util::FileUtils::ReadFile(kServerConfigCustomFilePath);
  if (jsonContents.empty()) {
    jsonContents = Anki::Util::FileUtils::ReadFile(kServerConfigDefaultFilePath);
    reader.parse(jsonContents, config);
    servConf = config["chipper"].asString();
    _usesCustServConfig = false;
    _usesEscapePod = false;
  }
  
  if (_usesCustServConfig) {
    if (reader.parse(jsonContents, config)) {
      if (config.isMember("chipper") && config["chipper"].isString()) {
        servConf = config["chipper"].asString();
      } else {
        LOG_WARNING("Failed to Find chipper url in the server config file. Could the config be empty?", "");
        servConf = "Invalid";
        _invalidServConfig = true;
      }
    } else {
      servConf = "Invalid";
      _invalidServConfig = true;
    }
  }

  const ColoredText checking("TESTING...", NamedColors::BLUE);
  const ColoredText reachable("REACHABLE", NamedColors::GREEN);
  const ColoredText unreachable("UNREACHABLE", NamedColors::RED);

  auto getStatusString = [](const auto& status) {
    switch (status) {
      case CloudMic::ConnectionCode::Available:   { return ColoredText("CONNECTED",    NamedColors::GREEN); }
      case CloudMic::ConnectionCode::Connectivity:{ return ColoredText("ANKI2 DOWN",   NamedColors::RED); }
      case CloudMic::ConnectionCode::Tls:         { return ColoredText("CERT BAD",     NamedColors::RED); }
      case CloudMic::ConnectionCode::Auth:        { return ColoredText("VC DOWN",      NamedColors::RED); }
      case CloudMic::ConnectionCode::Bandwidth:   { return ColoredText("BANDWIDTH",    NamedColors::RED); }
      default:                                    { return ColoredText("CHECKING...",  NamedColors::BLUE); }
    }
  };

  const ColoredText authStatus  = _testingNetwork ? checking : _hasAuthAccess  ? reachable : unreachable;
  const ColoredText anki2Status = _testingNetwork ? checking : getStatusString(_networkStatus);
  const ColoredText otaStatus  = _testingNetwork ? checking : _hasOTAAccess  ? reachable : unreachable;

  ColoredTextLines lines = {
                            { {"SERVER TYPE:"}, {_invalidServConfig ? "INVALID?" : _usesEscapePod ? "PRIVATE" : "PUBLIC"} },
                            { {"SERV:"}, {servConf} },
                            {},
                            { {"ANKI2:"}, anki2Status },
                            { {"AUTH:"}, authStatus },
                            { {"OTA:"}, otaStatus }
                           };
  DrawTextOnScreen(lines);
}

void FaceInfoScreenManager::DrawSensorInfo(const RobotState& state)
{
  char temp[32] = "";
  sprintf(temp,
          "SYS: %s",
          _sysconVersion.c_str());
  const std::string syscon = temp;


  sprintf(temp,
          "CLF: %4u %4u %4u %4u",
          state.cliffDataRaw[0],
          state.cliffDataRaw[1],
          state.cliffDataRaw[2],
          state.cliffDataRaw[3]);
  const std::string cliffs = temp;


  std::string prox1, prox2;
  if(!IsWhiskey())
  {
    sprintf(temp,
            "DIST:   %3umm",
            state.proxData.distance_mm);
    prox1 = temp;

    sprintf(temp,
            "        (%2.1f %2.1f %3.f)",
            state.proxData.signalIntensity,
            state.proxData.ambientIntensity,
            state.proxData.spadCount);
    prox2 = temp;
  }

  sprintf(temp,
          "TOUCH: %u",
          state.backpackTouchSensorRaw);
  const std::string touch = temp;

  #define IS_STATUS_FLAG_SET(x) ((state.status & (uint32_t)RobotStatusFlag::x) != 0)
  const bool batteryDisconnected = IS_STATUS_FLAG_SET(IS_BATTERY_DISCONNECTED);
  const bool batteryCharging     = IS_STATUS_FLAG_SET(IS_CHARGING);
  const bool batteryHot          = IS_STATUS_FLAG_SET(IS_BATTERY_OVERHEATED);
  const bool batteryLow          = IS_STATUS_FLAG_SET(IS_BATTERY_LOW);
  const bool shutdownImminent    = IS_STATUS_FLAG_SET(IS_SHUTDOWN_IMMINENT);

  sprintf(temp,
          "BATT:  %0.2fV   %s%s%s%s%s",
          state.batteryVoltage,
          batteryDisconnected ? "D" : " ",
          batteryCharging     ? "C" : " ",
          batteryHot          ? "H" : " ",
          batteryLow          ? "L" : " ",
          shutdownImminent    ? "S" : " ");
  const std::string batt = temp;

  sprintf(temp,
          "CHGR:  %0.2fV",
          state.chargerVoltage);
  const std::string charger = temp;

  sprintf(temp,
          "TEMP:  %uC (H) / %uC (B)",
          OSState::getInstance()->GetTemperature_C(),
          state.battTemp_C);
  const std::string tempC = temp;

  if(IsWhiskey())
  {
    DrawTextOnScreen({syscon, cliffs, touch, batt, charger, tempC});
  }
  else if (IsXray())
  {
    sprintf(temp,
            "DIST: %3umm (%2.1f %2.1f %3.f)",
            state.proxData.distance_mm,
            state.proxData.signalIntensity,
            state.proxData.ambientIntensity,
            state.proxData.spadCount);
    DrawTextOnScreen({syscon, cliffs, temp, touch, batt, charger, tempC});
  } 
  else {
    DrawTextOnScreen({syscon, cliffs, prox1, prox2, touch, batt, charger, tempC});
  }
}

void FaceInfoScreenManager::DrawBuildInfo() {
  auto *osstate = OSState::getInstance();
  const std::string osProject = "OS: " + OSProject;
  const std::string branch = "BRANCH: " + osstate->GetBuildBranch();
  const std::string indevOrRelease = "TYPE: " + osstate->GetRebuildIndevRelease();
  const std::string osVer = "VER: " + osstate->GetOSBuildVersion();
  const std::string sha = "SHA: " + osstate->GetBuildSha();
  const std::string creator = Creator;
  const std::string creatorWebsite = CreatorWebsite;
  DrawTextOnScreen({osProject, isDeployed() ? branch : indevOrRelease, osVer, sha, creator, creatorWebsite});
}

void FaceInfoScreenManager::DrawIMUInfo(const RobotState& state)
{
  char temp[32] = "";
  sprintf(temp,
          "%*.0f %*.2f",
          8,
          state.accel.x,
          8,
          state.gyro.x);
  const std::string accelGyroX = temp;

  sprintf(temp,
          "%*.2f %*.2f",
          8,
          state.accel.y,
          8,
          state.gyro.y);
  const std::string accelGyroY = temp;

  sprintf(temp,
          "%*.2f %*.2f",
          8,
          state.accel.z,
          8,
          state.gyro.z);
  const std::string accelGyroZ = temp;

  DrawTextOnScreen({"ACC:       GYRO:", accelGyroX, accelGyroY, accelGyroZ});
}

void FaceInfoScreenManager::DrawMotorInfo(const RobotState& state)
{
  char temp[32] = "";
  sprintf(temp, "HEAD:   %3.1f deg", RAD_TO_DEG(state.headAngle));
  const std::string head = temp;

  sprintf(temp, "LIFT:   %3.1f deg", RAD_TO_DEG(state.liftAngle));
  const std::string lift = temp;

  sprintf(temp, "LSPEED: %3.1f mm/s", state.lwheel_speed_mmps);
  const std::string lSpeed = temp;

  sprintf(temp, "RSPEED: %3.1f mm/s", state.rwheel_speed_mmps);
  const std::string rSpeed = temp;

  DrawTextOnScreen({head, lift, lSpeed, rSpeed});
}


void FaceInfoScreenManager::DrawMicInfo(const RobotInterface::MicData& micData)
{
  if(GetCurrScreenName() != ScreenName::MicInfo)
  {
    return;
  }

  //Get the intensity of the first sample in each channel and print them to a debug string.
  //(Should we instead use the max intensity of the first n samples per channel?)
  char temp[32] = "";
  sprintf(temp,
          "%d",
          micData.data[0]);
  const std::string micData0 = temp;

  sprintf(temp,
          "%d",
          micData.data[MicData::kSamplesPerBlockPerChannel]);
  const std::string micData1 = temp;

  sprintf(temp,
          "%d",
          micData.data[MicData::kSamplesPerBlockPerChannel*2]);
  const std::string micData2 = temp;

  sprintf(temp,
          "%d",
          micData.data[MicData::kSamplesPerBlockPerChannel*3]);
  const std::string micData3 = temp;

  DrawTextOnScreen({"MICS:", micData0, micData1, micData2, micData3});
}

void FaceInfoScreenManager::SetCustomText(const RobotInterface::DrawTextOnScreen& text)
{
  _customText = text;

  if(text.drawNow)
  {
    SetScreen(ScreenName::CustomText);
  }
}

void FaceInfoScreenManager::DrawCustomText()
{
  DrawTextOnScreen({std::string(_customText.text,
                                _customText.text_length)},
                   ColorRGBA(_customText.textColor.r,
                             _customText.textColor.g,
                             _customText.textColor.b),
                   ColorRGBA(_customText.bgColor.r,
                             _customText.bgColor.g,
                             _customText.bgColor.b),
                   { 0, FACE_DISPLAY_HEIGHT-10 }, 10, 3.f);
}
  
void FaceInfoScreenManager::DrawAlexaFace()
{
  if ( nullptr == _currScreen )
  {
    return;
  }

  static const int        kScreenTop            = 0;
  static const int        kIconToTextSpacing    = 0;
  static const ColorRGBA& kTextColor            = NamedColors::WHITE;
  static const int        kTextSpacing          = 14;
  static const int        kTextLineThickness    = 1;
  float      kDefaultTextScale     = IsXray() ? 0.3f : 0.4f;

  // draw the alexa icon ...

  Vision::ImageRGBA alexaIcon;
  alexaIcon.Load(_context->GetDataLoader()->GetSpritePaths()->GetAssetPath(kAlexaIconSpriteName));

  const int kIconTop  = kScreenTop;
  const int iconLeft  = ( FACE_DISPLAY_WIDTH - alexaIcon.GetNumCols() )  / 2.0f;
  const Point2f iconTopLeft( iconLeft, kIconTop );

  _scratchDrawingImg->DrawSubImage( Vision::ImageRGB565( alexaIcon ), iconTopLeft );

  // draw the texzt ...
  // todo: localization

  struct TextDataLine
  {
    std::string   text;
    float         scale = IsXray() ? 1.25f : 1.0f;
  };
  std::vector<TextDataLine> textVec;
  
  switch ( _currScreen->GetName() )
  {
    case ScreenName::AlexaPairing:
    {
      // we have confirmed it's ok to hardcode this url, but if it's been set for us already, use that
      const std::string& url = _alexaUrl.empty() ? "amazon.com/code" : _alexaUrl;
      textVec.push_back( { "Go to " + url } );
      textVec.push_back( { _alexaCode, 1.5f } );

      break;
    }

    case ScreenName::AlexaPairingSuccess:
    {
      textVec.push_back( { "You're ready to use Alexa." } );
      if (IsXray()) {
        textVec.push_back( { "Check out the Alexa App." } );
      } else {
      	textVec.push_back( { "Check out the Alexa App" } );
      	textVec.push_back( { "for things to try." } );
      }

      break;
    }

    case ScreenName::AlexaPairingExpired:
    {
      textVec.push_back( { "The code has expired." } );
      if (IsXray()) {
        textVec.push_back( { "Try again" } );
      } else {
        textVec.push_back( { "Retry to generate" } );
        textVec.push_back( { "a new code." } );
      }

      break;
    }

    case ScreenName::AlexaPairingFailed:
    {
      textVec.push_back( { "Something's gone wrong." } );
      textVec.push_back( { "Please try again." } );

      break;
    }

    default:
    {
      ANKI_VERIFY( false && "Unexpected alexa face", "FaceInfoScreenManager.DrawAlexaFace.Unexpected", "" );
      break;
    }
  }

  // loop through our lines of text and draw them centered on the screen
  int textLocationY = ( kIconTop + alexaIcon.GetNumRows() + kIconToTextSpacing );
  for ( const auto& line : textVec )
  {
    textLocationY += ( kTextSpacing * line.scale );
    _scratchDrawingImg->DrawTextCenteredHorizontally( line.text,
                                                      cv::QT_FONT_NORMAL,
                                                      kDefaultTextScale * line.scale,
                                                      kTextLineThickness,
                                                      kTextColor,
                                                      textLocationY,
                                                      false );
  }

  // This actually draws the scratch image to the screen
  DrawScratch();

  RobotInterface::SetHeadAngle headAction;
  headAction.angle_rad = MAX_HEAD_ANGLE;
  headAction.duration_sec = 1.0;
  headAction.max_speed_rad_per_sec = MAX_HEAD_SPEED_RAD_PER_S;
  headAction.accel_rad_per_sec2 = MAX_HEAD_ACCEL_RAD_PER_S2;
  SendAnimToRobot(std::move(headAction));
}
  
void FaceInfoScreenManager::DrawMuteAnimation()
{
  if( _currScreen == nullptr ) {
    return;
  }
  const bool muted = _context->GetMicDataSystem()->IsMicMuted();
  // The value of muted was set prior to this method call, so indicates a transition _to_ that state,
  // so play the on/off or off/on anim to reflect that
  const std::string animName = muted ? "anim_micstate_micoff_01" : "anim_micstate_micon_01";
  const bool shouldInterrupt = true;
  const bool shouldOverrideEyeHue = true;
  const bool shouldRenderInEyeHue = true;
  _animationStreamer->SetStreamingAnimation(animName, 0, 1, 0, shouldInterrupt,
                                            shouldOverrideEyeHue, shouldRenderInEyeHue);

}

void FaceInfoScreenManager::DrawAlexaNotification()
{
  if( _currScreen == nullptr ) {
    return;
  }

  const std::string animName = "anim_avs_notification_loop_01";
  const bool shouldInterrupt = true;
  const bool shouldOverrideEyeHue = true;
  const bool shouldRenderInEyeHue = false;
  _animationStreamer->SetStreamingAnimation(animName, 0, 1, 0, shouldInterrupt,
                                            shouldOverrideEyeHue, shouldRenderInEyeHue);
}

// Draws each element of the textVec on a separate line (spacing determined by textSpacing_pix)
// in textColor with a background of bgColor.
void FaceInfoScreenManager::DrawTextOnScreen(const std::vector<std::string>& textVec,
                                             const ColorRGBA& textColor,
                                             const ColorRGBA& bgColor,
                                             const Point2f& loc,
                                             u32 textSpacing_pix,
                                             f32 textScale)
{
  _scratchDrawingImg->FillWith( {bgColor.r(), bgColor.g(), bgColor.b()} );

  const f32 textLocX = loc.x();
  f32 textLocY = loc.y();
  // TODO: Expose line and location(?) as arguments
  const u8  textLineThickness = 8;

  textScale = IsXray() ? textScale - 0.05f : textScale;

  for(const auto& text : textVec)
  {
    _scratchDrawingImg->DrawText(
      {textLocX, textLocY},
      text.c_str(),
      textColor,
      textScale,
      textLineThickness);

    textLocY += textSpacing_pix;
  }

  DrawScratch();
}

void FaceInfoScreenManager::DrawTextOnScreen(const ColoredTextLines& lines,
                                             const ColorRGBA& bgColor,
                                             const Point2f& loc,
                                             u32 textSpacing_pix,
                                             f32 textScale)
{
  _scratchDrawingImg->FillWith( {bgColor.r(), bgColor.g(), bgColor.b()} );

  const u8  textLineThickness = 8;

  f32 textLocY = loc.y();
  for(const auto& line : lines)
  {
    f32 textOffsetX = loc.x();
    f32 textOffsetXRight = loc.x();
    for(const auto& coloredText : line)
    {
      f32 textLocX = textOffsetX;
      
      auto bbox = Vision::Image::GetTextSize(coloredText.text.c_str(), textScale, textLineThickness);
      if(coloredText.leftAlign)
      {
        textOffsetX += bbox.x();
      }
      else
      {
        // Right align text, need to account for the width of the text as DrawText expects the bottom left corner
        // location
        textLocX = FACE_DISPLAY_WIDTH - bbox.x() - textOffsetXRight;
        textOffsetXRight += bbox.x();
      }
      
      _scratchDrawingImg->DrawText({textLocX, textLocY},
                                   coloredText.text.c_str(),
                                   coloredText.color,
                                   textScale,
                                   textLineThickness);


    }
    textLocY += textSpacing_pix;
  }

  DrawScratch();
}

void FaceInfoScreenManager::DrawToF(const RangeDataDisplay& data)
{
  if(GetCurrScreenName() != ScreenName::ToF)
  {
    return;
  }
  
  Vision::ImageRGB565& img = *_scratchDrawingImg;
  const auto& clearColor = NamedColors::BLACK;
  img.FillWith( {clearColor.r(), clearColor.g(), clearColor.b()} );

  // Draw the range data in a 4x4 grid where each cell is one of the range ROIs
  const u32 gridHeight = FACE_DISPLAY_HEIGHT / 4;
  const u32 gridWidth = FACE_DISPLAY_WIDTH / 4;
  for(const auto& rangeData : data.data)
  {
    int roi = rangeData.roi;
    
    const u32 x = (roi % 4) * gridWidth;
    const u32 y = (roi / 4) * gridHeight;
    const Rectangle<f32> rect(x, y, gridWidth-1, gridHeight-1); // -1 for 1 pixel borders

    // Assuming max range is 1m
    f32 temp = std::max(rangeData.processedRange_mm, 0.000001f); // Prevent divide by zero
    temp = std::min(temp, 1000.f) / 1000.f;

    // Scale color based on distance
    u8 color = 255 * temp;

    u8 status = rangeData.status;

    // Signal quality is signalRate / spadCount
    float tempDiv = (rangeData.spadCount == 0 ? -1 : rangeData.spadCount);
    float signalQuality = (f32)(rangeData.signalRate_mcps / tempDiv);

    // Default background color is green
    // unless this ROI reported an invalid status in which the background
    // is red
    ColorRGBA bg(0, (u8)(255-color), 0);
    if(status != 0)
    {
      bg = ColorRGBA((u8)255, (u8)0, (u8)0);
      color = 255;
    }

    img.DrawFilledRect(rect, bg);

    const float kTextScale = 0.3f;
    const int kTextThickness = 1;
    
    // Draw three things in each cell, distance (top left), status (top right), and signal quality (bottom left)
    Point2f loc(x, y + 8); // Draw text 8 pixels below top cell border
    const u8 textColor = (color > 128 ? 255 : 0); // Make text color opposite of background for readability
    img.DrawText(loc,
                 std::to_string((u32)(rangeData.processedRange_mm)),
                 {textColor, textColor, textColor},
                 kTextScale,
                 false,
                 kTextThickness);

    // Range status is drawn a fixed amount from range distance (close to top right corner of cell)
    const f32 xPos = loc.x() + (u32)(2.75f*(f32)kDefaultTextSpacing_pix);
    img.DrawText({xPos, loc.y()},
                 std::to_string(status),
                 {textColor, textColor, textColor},
                 kTextScale,
                 false,
                 kTextThickness);

    const int yOffset = Vision::Image::GetTextSize(std::to_string((u32)(rangeData.processedRange_mm)),
                                                   kTextScale,
                                                   kTextThickness).y();
    const f32 yPos = loc.y() + yOffset + 1; // +1 for extra spacing between text lines
    char t[8];
    sprintf(t, "%2.1f", signalQuality);
    img.DrawText({loc.x(), yPos},
                 std::string(t),
                 {textColor, textColor, textColor},
                 kTextScale,
                 false,
                 kTextThickness);
  }  
  
  DrawScratch();
}


void FaceInfoScreenManager::EnablePairingScreen(bool enable)
{
  if (enable && GetCurrScreenName() != ScreenName::Pairing) {
    LOG_INFO("FaceInfoScreenManager.EnablePairingScreen.Enable", "");
    SetScreen(ScreenName::Pairing);
  } else if (!enable && GetCurrScreenName() == ScreenName::Pairing) {
    LOG_INFO("FaceInfoScreenManager.EnablePairingScreen.Disable", "");
    // TODO: it's possible that the user entered the app pairing screen during Alexa pairing,
    // in which case the face should return to the Alexa screen when app pairing is complete
    SetScreen(ScreenName::None);
  }
}
  
void FaceInfoScreenManager::EnableAlexaScreen(ScreenName screenName, const std::string& code, const std::string& url)
{
  const bool validNewScreen = IsAlexaScreen(screenName) || (screenName == ScreenName::None);
  if (!ANKI_VERIFY(validNewScreen, "FaceInfoScreenManager.EnableAlexaPairingScreen.Invalid",
                   "Screen %d is invalid", (int)screenName))
  {
    return;
  }
  
  const auto currScreen = GetCurrScreenName();
  const bool isAlexaScreen = IsAlexaScreen(currScreen);
  
  if ((screenName == ScreenName::AlexaPairing) && (GetCurrScreenName() != ScreenName::AlexaPairing)) {
    _alexaCode = code;
    _alexaUrl = url;

    LOG_INFO("FaceInfoScreenManager.EnableAlexaPairingScreen.Code", "");

    DASMSG(pairing_code_displayed, "alexa.pairing_code_displayed", "A code to pair with AVS has been displayed");
    DASMSG_SEND();

    SetScreen(ScreenName::AlexaPairing);
  } else if ((screenName == ScreenName::AlexaPairingSuccess) && (currScreen != ScreenName::AlexaPairingSuccess)) {
    LOG_INFO("FaceInfoScreenManager.EnableAlexaPairingScreen.Success", "");
    SetScreen(ScreenName::AlexaPairingSuccess);
  } else if ((screenName == ScreenName::AlexaPairingFailed) && (currScreen != ScreenName::AlexaPairingFailed)) {
    LOG_INFO("FaceInfoScreenManager.EnableAlexaPairingScreen.Failed", "");
    SetScreen(ScreenName::AlexaPairingFailed);
  } else if ((screenName == ScreenName::AlexaPairingExpired) && (currScreen != ScreenName::AlexaPairingExpired)) {
    LOG_INFO("FaceInfoScreenManager.EnableAlexaPairingScreen.Expired", "");
    SetScreen(ScreenName::AlexaPairingExpired);
  } else if ((screenName == ScreenName::None) && isAlexaScreen) {
    LOG_INFO("FaceInfoScreenManager.EnableAlexaPairingScreen.Done", "");
    SetScreen(ScreenName::None);
  }
}
  
void FaceInfoScreenManager::ToggleMute(const std::string& reason)
{
  _context->GetMicDataSystem()->ToggleMicMute();

  if( _context->GetMicDataSystem()->IsMicMuted() ) {
    DASMSG(microphone_off_message, "robot.microphone_off", "Microphone disabled (muted)");
    DASMSG_SET(s1, reason, "reason (how it was toggled)");
    DASMSG_SEND();
  }
  else {
    DASMSG(microphone_on_message, "robot.microphone_on", "Microphone enabled (unmuted)");
    DASMSG_SET(s1, reason, "reason (how it was toggled)");
    DASMSG_SEND();
  }
  
  if ((_currScreen != nullptr) && (_currScreen->GetName() == ScreenName::ToggleMute)) {
    // abort current animation and restart new one
    DrawMuteAnimation();
    _currScreen->RestartTimeout();
  } else {
    SetScreen(ScreenName::ToggleMute);
  }
}
  
void FaceInfoScreenManager::StartAlexaNotification()
{
  SetScreen(ScreenName::AlexaNotification);
}
  
void FaceInfoScreenManager::EnableMirrorModeScreen(bool enable)
{
  // As long as we're not in a screen that's already doing mirror mode
  // and we are not on the pairing screen
  // don't jump to the mirror mode screen
  if (GetCurrScreenName() != ScreenName::Camera && 
      GetCurrScreenName() != ScreenName::CameraMotorTest &&
      GetCurrScreenName() != ScreenName::Pairing) {  

    if (enable && GetCurrScreenName() != ScreenName::MirrorMode) {
      LOG_INFO("FaceInfoScreenManager.EnableMirrorModeScreen.Enable", "");
      SetScreen(ScreenName::MirrorMode);
    } else if (!enable && GetCurrScreenName() == ScreenName::MirrorMode) {
      LOG_INFO("FaceInfoScreenManager.EnableMirrorModeScreen.Disable", "");
      SetScreen(ScreenName::None);
    }
    
  }
}

void FaceInfoScreenManager::DrawScratch()
{

  if (ScreenNeedsVerticalMenu(GetCurrScreenName()))
  {
    _currScreen->DrawMenuVertical(*_scratchDrawingImg);
  } else {
    _currScreen->DrawMenu(*_scratchDrawingImg);
  }

  // Draw white pixel in top-right corner of main customer support screen
  // to indicate that debug screens are unlocked
  const bool drawDebugScreensEnabledPixel = _debugInfoScreensUnlocked &&
                                            GetCurrScreenName() == ScreenName::Main;
  if (drawDebugScreensEnabledPixel) {
    Rectangle<f32> rect(FACE_DISPLAY_WIDTH - 2, 0, 2, 2);
    _scratchDrawingImg->DrawFilledRect(rect, NamedColors::WHITE);
  }

  FaceDisplay::getInstance()->DrawToFaceDebug(*_scratchDrawingImg);
}

void FaceInfoScreenManager::Reboot()
{
#ifdef SIMULATOR
  LOG_WARNING("FaceInfoScreenManager.Reboot.NotSupportInSimulator", "");
  return;
#else
  // Need to call reboot in forked process for some reason.
  // Otherwise, reboot doesn't actually happen.
  // Also useful for transitioning to "REBOOTING..." screen anyway.
  sync();
  pid_t pid = fork();
  if (pid == 0)
  {
    // child process
    execl("/bin/systemctl", "reboot", 0);  // Graceful reboot
  }
  else if (pid > 0)
  {
    // parent process
    LOG_INFO("FaceInfoScreenManager.Reboot.Rebooting", "");
  }
  else
  {
    // fork failed
    LOG_WARNING("FaceInfoScreenManager.Reboot.Failed", "");
  }

#endif
}

void FaceInfoScreenManager::UpdateCameraTestMode(uint32_t curTime_ms)
{
  const ScreenName curScreen = FaceInfoScreenManager::getInstance()->GetCurrScreenName();
  if(curScreen != ScreenName::CameraMotorTest)
  {
    return;
  }

  // Every alternateTime_ms, while we are in the camera test mode,
  // send alternating motor commands
  static const uint32_t alternateTime_ms = 2000;
  static BaseStationTime_t lastMovement_ms = curTime_ms;
  if(curTime_ms - lastMovement_ms > alternateTime_ms)
  {
    lastMovement_ms = curTime_ms;
    static bool up = false;

    RobotInterface::SetHeadAngle head;
    head.angle_rad = (up ? MAX_HEAD_ANGLE : MIN_HEAD_ANGLE);
    head.duration_sec = alternateTime_ms / 1000.f;
    head.max_speed_rad_per_sec = MAX_HEAD_SPEED_RAD_PER_S;
    head.accel_rad_per_sec2 = MAX_HEAD_ACCEL_RAD_PER_S2;
      
    RobotInterface::SetLiftHeight lift;
    lift.height_mm = (up ? LIFT_HEIGHT_CARRY : 50);
    lift.duration_sec = alternateTime_ms / 1000.f;
    lift.max_speed_rad_per_sec = MAX_LIFT_SPEED_RAD_PER_S;
    lift.accel_rad_per_sec2 = MAX_LIFT_ACCEL_RAD_PER_S2;

    RobotInterface::DriveWheels wheels;
    wheels.lwheel_speed_mmps = (up ? 60 : -60);
    wheels.rwheel_speed_mmps = (up ? 60 : -60);
    wheels.lwheel_accel_mmps2 = MAX_WHEEL_ACCEL_MMPS2;
    wheels.rwheel_accel_mmps2 = MAX_WHEEL_ACCEL_MMPS2;

    SendAnimToRobot(std::move(head));
    SendAnimToRobot(std::move(lift));
    SendAnimToRobot(std::move(wheels));

    up = !up;
  }
}

bool FaceInfoScreenManager::CanEnterPairingFromScreen(const ScreenName& screenName) const
{
  switch (screenName)
  {
    case ScreenName::None:
    case ScreenName::FAC:
    case ScreenName::CustomText:
    case ScreenName::Pairing:
    case ScreenName::MirrorMode:
    case ScreenName::AlexaPairing:
    case ScreenName::AlexaPairingSuccess:
    case ScreenName::AlexaPairingFailed:
    case ScreenName::AlexaPairingExpired:
    case ScreenName::ToggleMute:
    case ScreenName::AlexaNotification:
      return true;
    default:
      return false;
  }
}
  
bool FaceInfoScreenManager::IsAlexaScreen(const ScreenName& screenName) const
{
  switch (screenName) {
    case ScreenName::AlexaPairing:
    case ScreenName::AlexaPairingSuccess:
    case ScreenName::AlexaPairingFailed:
    case ScreenName::AlexaPairingExpired:
      return true;
    default:
      return false;
  }
}
  
bool FaceInfoScreenManager::ScreenNeedsWait(const ScreenName& screenName) const
{
  switch (screenName) {
    case ScreenName::AlexaPairing:
    case ScreenName::AlexaPairingSuccess:
    case ScreenName::AlexaPairingFailed:
    case ScreenName::AlexaPairingExpired:
    case ScreenName::ToggleMute:
    case ScreenName::AlexaNotification:
      return true;
    default:
      return false;
  }
}

bool FaceInfoScreenManager::ScreenNeedsVerticalMenu(const ScreenName& screenName) const
{
  switch (screenName) {
    case ScreenName::AutoUpdates:
    case ScreenName::BackpackLightsMenu:
    case ScreenName::BackpackLightsDot:
    case ScreenName::Camera:
    case ScreenName::ConfigurationSubmenu:
    case ScreenName::ConfigurationSubmenu2:
    case ScreenName::ConfigurationSubmenu3:
    case ScreenName::DisableAutoUpdates:
    case ScreenName::DTTBEyeSettings:
    case ScreenName::SleepSettings:
    case ScreenName::SetFrequency:
    case ScreenName::TTS:
    case ScreenName::UserDataSubmenu:
      return true;
    default:
      return false;
  }
}

void FaceInfoScreenManager::SelfTestEnd(Anim::AnimationStreamer* animStreamer)
{
  const ScreenName curScreen = FaceInfoScreenManager::getInstance()->GetCurrScreenName();
  if(curScreen != ScreenName::SelfTestRunning)
  {
    return;
  }

  animStreamer->EnableKeepFaceAlive(true, 0);
  _context->GetBackpackLightComponent()->SetSelfTestRunning(false);
  
  SetScreen(ScreenName::Main);
}

} // namespace Vector
} // namespace Anki
