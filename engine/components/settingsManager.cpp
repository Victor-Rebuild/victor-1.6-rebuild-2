/**
 * File: settingsManager.cpp
 *
 * Author: Paul Terry
 * Created: 6/8/18
 *
 * Description: Stores robot settings on robot; accepts and sets new settings
 *
 * Copyright: Anki, Inc. 2018
 *
 **/

#include "engine/components/settingsManager.h"

#include "engine/components/jdocsManager.h"
#include "engine/components/rebuildConfig.h"
#include "engine/components/robotHealthReporter.h"
#include "engine/components/settingsCommManager.h"
#include "engine/robot.h"
#include "engine/robotDataLoader.h"
#include "engine/robotInterface/messageHandler.h"

#include "coretech/common/engine/utils/timer.h"
#include "util/console/consoleInterface.h"
#include "util/environment/locale.h"

#include "clad/robotInterface/messageEngineToRobot.h"
#include "util/fileUtils/fileUtils.h"
#include "util/logging/logging.h"

#include <anki/cozmo/shared/factory/emrHelper_vicos.h>
#include <cstdint>
#include <sys/wait.h>
#include <thread>
#include <atomic>
#include <chrono>

#define LOG_CHANNEL "SettingsManager"

namespace Anki
{
  namespace Vector
  {

    namespace
    {
      static const char *kConfigDefaultValueKey = "defaultValue";
      static const char *kConfigUpdateCloudOnChangeKey = "updateCloudOnChange";

      const size_t kMaxTicksToClear = 3;

      struct RebuildXMBColor {
          float hue;
          float saturation;
      };

      float GetRebuildXMBBrightnessForHour(int8_t hour, int8_t minute) {
          const float brightness[] = {
              0.13f, 0.08333334f, 0.16666667f, 0.25f, 0.33333333f, 0.41666667f,
              0.5f, 0.58333333f, 0.66666667f, 0.75f, 0.83333333f, 0.91666667f,
              1.0f, 0.91666667f, 0.83333333f, 0.75f, 0.66666667f, 0.58333333f, 0.5f,
              0.41666667f, 0.33333333f, 0.25f, 0.16666667f,  0.13f
          };
          

        float currentBrightness = brightness[hour];
        float nextBrightness = brightness[(hour + 1) % 24];
        
        float t = minute / 60.0f;
        return currentBrightness + (nextBrightness - currentBrightness) * t;
      }

      float InterpolateHue(float hue1, float hue2, float t) {
          float diff = hue2 - hue1;
          
          if (diff > 0.5f) {
              diff -= 1.0f;
          } else if (diff < -0.5f) {
              diff += 1.0f;
          }
          
          float result = hue1 + diff * t;
          
          if (result < 0.0f) {
              result += 1.0f;
          } else if (result > 1.0f) {
              result -= 1.0f;
          }
          
          return result;
      }

      RebuildXMBColor GetInterpolatedRebuildXMBColor(int8_t month, int8_t day, int8_t hour, int8_t minute) {
          struct ColorEntry {
              int8_t month;
              int8_t day;
              float hue;
              float saturation;
          };
          
          const ColorEntry colors[] = {
              {1, 15, 0.167f, 0.5f},
              {1, 24, 0.083f, 0.75f},
              {2, 15, 0.222f, 0.6f},
              {2, 24, 0.333f, 1.0f},
              {3, 15, 0.917f, 0.3f},
              {3, 24, 0.917f, 0.85f},
              {4, 15, 0.0f, 0.0f},
              {4, 24, 0.333f, 1.0f},
              {5, 15, 0.833f, 0.2f},
              {5, 24, 0.833f, 1.0f},
              {6, 15, 0.556f, 0.3f},
              {6, 24, 0.5f, 1.0f},
              {7, 15, 0.667f, 1.0f},
              {7, 24, 0.667f, 1.0f},
              {8, 15, 0.833f, 1.0f},
              {8, 24, 0.792f, 1.0f},
              {9, 15, 0.0f, 0.85f},
              {9, 24, 0.167f, 0.5f},
              {10, 15, 0.083f, 0.65f},
              {10, 24, 0.083f, 0.75f},
              {11, 15, 0.983f, 0.85f},
              {11, 24, 0.0f, 1.0f},
              {12, 15, 0.792f, 0.2f},
              {12, 24, 0.0f, 0.0f}
          };
          
          RebuildXMBColor fromColor, toColor;
          float t = 0.0f;
          
          if (day >= 1 && day <= 11) {
              int8_t prevMonth = month - 1;
              if (prevMonth < 1) prevMonth = 12;
              int8_t idx = (prevMonth - 1) * 2 + 1;
              fromColor = {colors[idx].hue, colors[idx].saturation};
              toColor = fromColor;
              t = 0.0f;
          }
          else if (day >= 12 && day <= 14) {
              int8_t prevMonth = month - 1;
              if (prevMonth < 1) prevMonth = 12;
              int8_t prevIdx = (prevMonth - 1) * 2 + 1;
              int8_t currIdx = (month - 1) * 2;
              
              fromColor = {colors[prevIdx].hue, colors[prevIdx].saturation};
              toColor = {colors[currIdx].hue, colors[currIdx].saturation};
              
              float dayInPeriod = day - 12;
              float hourProgress = (hour * 60.0f + minute) / (24.0f * 60.0f);
              t = (dayInPeriod + hourProgress) / 3.0f;
          }
          else if (day == 15 || (day >= 16 && day <= 20)) {
              int8_t idx = (month - 1) * 2;
              fromColor = {colors[idx].hue, colors[idx].saturation};
              toColor = fromColor;
              t = 0.0f;
          }
          else if (day >= 21 && day <= 23) {
              int8_t fromIdx = (month - 1) * 2;
              int8_t toIdx = (month - 1) * 2 + 1;
              
              fromColor = {colors[fromIdx].hue, colors[fromIdx].saturation};
              toColor = {colors[toIdx].hue, colors[toIdx].saturation};
              
              float dayInPeriod = day - 21;
              float hourProgress = (hour * 60.0f + minute) / (24.0f * 60.0f);
              t = (dayInPeriod + hourProgress) / 3.0f;
          }
          else {
              int8_t idx = (month - 1) * 2 + 1;
              fromColor = {colors[idx].hue, colors[idx].saturation};
              toColor = fromColor;
              t = 0.0f;
          }
          
          float interpolatedHue = InterpolateHue(fromColor.hue, toColor.hue, t);
          float interpolatedSat = fromColor.saturation + 
                                  (toColor.saturation - fromColor.saturation) * t;
          
          return {interpolatedHue, interpolatedSat};
      }
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    SettingsManager::SettingsManager()
        : IDependencyManagedComponent(this, RobotComponentID::SettingsManager), _hasPendingSettingsRequest(false)
    {
    }

    SettingsManager::~SettingsManager()
    {
      // Stop the rainbow eye thread if it's active
      if (_rainbowEyeThread.joinable())
      {
        LOG_INFO("SettingsManager.Destructor", "Stopping Rainbow Eyes thread during shutdown");
        _stopRainbowEyeThread.store(true, std::memory_order_release);
        _rainbowEyeCV.notify_all();
        _rainbowEyeThread.join();
      }

      if (_rebuildEyeThread.joinable())
      {
        LOG_INFO("SettingsManager.Destructor", "Stopping Rebuild Eyes thread during shutdown");
        _stopRebuildEyeThread.store(true, std::memory_order_release);
        _rebuildEyeCV.notify_all();
        _rebuildEyeThread.join();
      }
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::InitDependent(Robot *robot, const RobotCompMap &dependentComponents)
    {
      _robot = robot;
      _jdocsManager = &robot->GetComponent<JdocsManager>();
      _audioClient = robot->GetAudioClient();

      _settingsConfig = &robot->GetContext()->GetDataLoader()->GetSettingsConfig();

      // let's register for callbacks we care about
      {
        using namespace RobotInterface;
        MessageHandler *messageHandler = robot->GetRobotMessageHandler();

        // eye color settings are triggered via the AnimEvent::CHANGE_EYE_COLOR animation event
        // listen for this event, and if we have a pending request for an eye_color change, we can trigger it
        // this allows us to trigger the request then play the animation in whatever way we'd like (vs. forcing other systems
        // to listen for the callback explicitly)
        AddSignalHandle(messageHandler->Subscribe(RobotToEngineTag::animEvent, [this](const AnkiEvent<RobotToEngine> &event)
                                                  {
      const AnimationEvent& animEvent = event.GetData().Get_animEvent();
      if (animEvent.event_id == AnimEvent::CHANGE_EYE_COLOR)
      {
        if (IsSettingsUpdateRequestPending(external_interface::RobotSetting::eye_color))
        {
          ApplyPendingSettingsUpdate(external_interface::RobotSetting::eye_color, true);
        }

        if (IsSettingsUpdateRequestPending(external_interface::RobotSetting::custom_eye_color))
        {
          ApplyPendingSettingsUpdate(external_interface::RobotSetting::custom_eye_color, true);
        }
      } }));
      }

      // Call the JdocsManager to see if our robot settings jdoc file exists
      bool settingsDirty = false;
      const bool jdocNeedsCreation = _jdocsManager->JdocNeedsCreation(external_interface::JdocType::ROBOT_SETTINGS);
      _currentSettings.clear();
      if (jdocNeedsCreation)
      {
        LOG_INFO("SettingsManager.InitDependent.NoSettingsJdocFile",
                 "Settings jdoc file not found; one will be created shortly");
      }
      else
      {
        _currentSettings = _jdocsManager->GetJdocBody(external_interface::JdocType::ROBOT_SETTINGS);

        if (_jdocsManager->JdocNeedsMigration(external_interface::JdocType::ROBOT_SETTINGS))
        {
          DoJdocFormatMigration();
          settingsDirty = true;
        }
      }

      // Ensure current settings has each of the defined settings;
      // if not, initialize each missing setting to default value
      for (Json::ValueConstIterator it = _settingsConfig->begin(); it != _settingsConfig->end(); ++it)
      {
        if (!_currentSettings.isMember(it.name()))
        {
          const Json::Value &item = (*it);
          const Json::Value defaultValue = item[kConfigDefaultValueKey];

          _currentSettings[it.name()] = defaultValue;

          if (!defaultValue.isObject())
          {
            LOG_INFO("SettingsManager.InitDependent.AddDefaultItem", "Adding setting with key %s and default value %s",
                     it.name().c_str(), defaultValue.asString().c_str());
          }
          else
          {
            Json::StyledWriter writer;

            LOG_INFO("SettingsManager.InitDependent.AddDefaultItem", "Adding setting with key %s and default value %s",
                     it.name().c_str(), writer.write(defaultValue).c_str());
          }

          settingsDirty = true;
        }
      }

      // Now look through current settings, and remove any item
      // that is no longer defined in the config
      std::vector<std::string> keysToRemove;
      for (Json::ValueConstIterator it = _currentSettings.begin(); it != _currentSettings.end(); ++it)
      {
        if (!_settingsConfig->isMember(it.name()))
        {
          keysToRemove.push_back(it.name());
        }
      }
      for (const auto &key : keysToRemove)
      {
        LOG_INFO("SettingsManager.InitDependent.RemoveItem",
                 "Removing setting with key %s", key.c_str());
        _currentSettings.removeMember(key);
        settingsDirty = true;
      }

      if (settingsDirty)
      {
        static const bool kSaveToCloudImmediately = false;
        static const bool kSetCloudDirtyIfNotImmediate = !jdocNeedsCreation;
        UpdateSettingsJdoc(kSaveToCloudImmediately, kSetCloudDirtyIfNotImmediate);
      }

      // Register the actual setting application methods, for those settings that want to execute code when changed:
      _settingSetters[external_interface::RobotSetting::master_volume] = {false, &SettingsManager::ValidateSettingMasterVolume, &SettingsManager::ApplySettingMasterVolume};
      _settingSetters[external_interface::RobotSetting::eye_color] = {true, &SettingsManager::ValidateSettingEyeColor, &SettingsManager::ApplySettingEyeColor};
      _settingSetters[external_interface::RobotSetting::custom_eye_color] = {true, &SettingsManager::ValidateSettingEyeColor, &SettingsManager::ApplySettingCustomEyeColor};
      _settingSetters[external_interface::RobotSetting::locale] = {false, &SettingsManager::ValidateSettingLocale, &SettingsManager::ApplySettingLocale};
      _settingSetters[external_interface::RobotSetting::time_zone] = {false, nullptr, &SettingsManager::ApplySettingTimeZone};
      _settingSetters[external_interface::RobotSetting::default_location] = {false, &SettingsManager::ValidateSettingDefaultLocation, nullptr};
      _settingSetters[external_interface::RobotSetting::button_wakeword] = {false, &SettingsManager::ValidateSettingButtonWakeWord, &SettingsManager::ApplySettingButtonWakeWord};

      for (auto &iter : _settingSetters)
      {
        iter.second.callbackSignal.reset(new SettingsSignal());
      }

      _jdocsManager->RegisterOverwriteNotificationCallback(external_interface::JdocType::ROBOT_SETTINGS, [this]()
                                                           {
    _currentSettings = _jdocsManager->GetJdocBody(external_interface::JdocType::ROBOT_SETTINGS);
    ApplyAllCurrentSettings(); });

      _jdocsManager->RegisterFormatMigrationCallback(external_interface::JdocType::ROBOT_SETTINGS, [this]()
                                                     { DoJdocFormatMigration(); });

      // Finally, set a flag so we will apply all of the settings
      // we just loaded and/or set, in the first update
      _applySettingsNextTick = true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::UpdateDependent(const RobotCompMap &dependentComps)
    {
      if (_applySettingsNextTick)
      {
        _applySettingsNextTick = false;
        ApplyAllCurrentSettings();

        auto &settingsCommManager = _robot->GetComponent<SettingsCommManager>();
        settingsCommManager.RefreshConsoleVars();
      }

      if (_hasPendingSettingsRequest && !_settingsUpdateRequest.isClaimed)
      {
        const size_t currTick = BaseStationTimer::getInstance()->GetTickCount();
        const size_t dt = currTick - _settingsUpdateRequest.tickRequested;
        if (dt >= kMaxTicksToClear)
        {
          LOG_INFO("SettingsManager.UpdateDependent",
                   "Setting update request '%s' has been pending for %zu ticks, forcing a clear",
                   RobotSetting_Name(_settingsUpdateRequest.setting).c_str(),
                   dt);

          ApplyRobotSetting(_settingsUpdateRequest.setting, true);
          _hasPendingSettingsRequest = false;
        }
      }
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::SetRobotSetting(const external_interface::RobotSetting robotSetting,
                                          const Json::Value &valueJson,
                                          const bool updateSettingsJdoc,
                                          bool &ignoredDueToNoChange)
    {
      ignoredDueToNoChange = false;

      const std::string key = RobotSetting_Name(robotSetting);
      if (!_currentSettings.isMember(key))
      {
        LOG_ERROR("SettingsManager.SetRobotSetting.InvalidKey", "Invalid key %s; ignoring", key.c_str());
        return false;
      }

      const Json::Value prevValue = _currentSettings[key];
      if (prevValue == valueJson)
      {
        // If the value is not actually changing, don't do anything.
        // Currently (8/22/2018) the app sends the UpdateSettings request with all robot
        // settings in it, whether they've changed or not.  This is until they get some
        // proto code generation issue worked on.  In the meantime, this helps because
        // otherwise the application methods all get called; one bad effect is that if
        // the user changes ANY setting, they always get the 'robot eye color change'
        // behavior.
        ignoredDueToNoChange = true;
        return false;
      }

      _currentSettings[key] = valueJson;

      bool success = ApplyRobotSetting(robotSetting, false);
      if (!success)
      {
        _currentSettings[key] = prevValue; // Restore previous good value
        return false;
      }

      if (updateSettingsJdoc)
      {
        const bool saveToCloudImmediately = DoesSettingUpdateCloudImmediately(robotSetting);
        const bool setCloudDirtyIfNotImmediate = saveToCloudImmediately;
        static const bool sendJdocsChangedMessage = true;
        success = UpdateSettingsJdoc(saveToCloudImmediately, setCloudDirtyIfNotImmediate, sendJdocsChangedMessage);
      }

      return success;
    }

    bool SettingsManager::SetRobotEyeColorSetting(const Json::Value &valueJson,
                                                  const bool updateSettingsJdoc,
                                                  bool &ignoredDueToNoChange)
    {
      const std::string key = RobotSetting_Name(external_interface::RobotSetting::eye_color);
      static const std::string &customEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::custom_eye_color);
      ignoredDueToNoChange = false;

      const Json::Value prevValue = _currentSettings[key];
      if (prevValue == valueJson)
      {
        // If the value is not actually changing, don't do anything.
        // Currently (8/22/2018) the app sends the UpdateSettings request with all robot
        // settings in it, whether they've changed or not.  This is until they get some
        // proto code generation issue worked on.  In the meantime, this helps because
        // otherwise the application methods all get called; one bad effect is that if
        // the user changes ANY setting, they always get the 'robot eye color change'
        // behavior.
        ignoredDueToNoChange = true;
        return false;
      }

      Json::Value customEyeColor = _currentSettings[customEyeColorKey];
      customEyeColor[kCustomEyeColorEnabledKey] = false;
      _currentSettings[customEyeColorKey] = customEyeColor;

      return SetRobotSetting(external_interface::RobotSetting::eye_color, valueJson, updateSettingsJdoc, ignoredDueToNoChange) || SetRobotSetting(external_interface::RobotSetting::custom_eye_color, valueJson, updateSettingsJdoc, ignoredDueToNoChange);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Signal::SmartHandle SettingsManager::RegisterSettingsCallbackOnSet(const external_interface::RobotSetting key, const std::function<SettingsCallbackOnSetFunc> &cbFun)
    {
      auto got = _settingSetters.find(key);
      if (got != _settingSetters.end())
      {
        const auto &callbackSignal = got->second.callbackSignal;
        return callbackSignal->ScopedSubscribe(cbFun);
      }

      return Signal::SmartHandle(nullptr);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    std::string SettingsManager::GetRobotSettingAsString(const external_interface::RobotSetting key) const
    {
      const std::string &keyString = RobotSetting_Name(key);
      if (!_currentSettings.isMember(keyString))
      {
        LOG_ERROR("SettingsManager.GetRobotSettingAsString.InvalidKey", "Invalid key %s", keyString.c_str());
        return "Invalid";
      }

      return _currentSettings[keyString].asString();
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::GetRobotSettingAsBool(const external_interface::RobotSetting key) const
    {
      const std::string &keyString = RobotSetting_Name(key);
      if (!_currentSettings.isMember(keyString))
      {
        LOG_ERROR("SettingsManager.GetRobotSettingAsBool.InvalidKey", "Invalid key %s", keyString.c_str());
        return false;
      }

      return _currentSettings[keyString].asBool();
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    uint32_t SettingsManager::GetRobotSettingAsUInt(const external_interface::RobotSetting key) const
    {
      const std::string &keyString = RobotSetting_Name(key);
      if (!_currentSettings.isMember(keyString))
      {
        LOG_ERROR("SettingsManager.GetRobotSettingAsUInt.InvalidKey", "Invalid key %s", keyString.c_str());
        return 0;
      }

      return _currentSettings[keyString].asUInt();
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Json::Value SettingsManager::GetRobotSettingAsJson(const external_interface::RobotSetting key) const
    {
      const std::string& keyString = RobotSetting_Name(key);
      if (!_currentSettings.isMember(keyString))
      {
        LOG_ERROR("SettingsManager.GetRobotSettingAsJson.InvalidKey", "Invalid key %s", keyString.c_str());
        return Json::Value();
      }
      return _currentSettings[keyString];
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::DoesSettingUpdateCloudImmediately(const external_interface::RobotSetting key) const
    {
      const std::string &keyString = RobotSetting_Name(key);
      const auto &config = (*_settingsConfig)[keyString];
      const bool saveToCloudImmediately = config[kConfigUpdateCloudOnChangeKey].asBool();
      return saveToCloudImmediately;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::UpdateSettingsJdoc(const bool saveToCloudImmediately,
                                             const bool setCloudDirtyIfNotImmediate,
                                             const bool sendJdocsChangedMessage)
    {
      static const bool saveToDiskImmediately = true;
      const bool success = _jdocsManager->UpdateJdoc(external_interface::JdocType::ROBOT_SETTINGS,
                                                     &_currentSettings,
                                                     saveToDiskImmediately,
                                                     saveToCloudImmediately,
                                                     setCloudDirtyIfNotImmediate,
                                                     sendJdocsChangedMessage);
      return success;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::ApplyAllCurrentSettings()
    {
      LOG_INFO("SettingsManager.ApplyAllCurrentSettings", "Applying all current robot settings");
      for (Json::ValueConstIterator it = _currentSettings.begin(); it != _currentSettings.end(); ++it)
      {
        external_interface::RobotSetting robotSetting;
        RobotSetting_Parse(it.name(), &robotSetting);
        ApplyRobotSetting(robotSetting);
      }
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplyRobotSetting(const external_interface::RobotSetting robotSetting, bool force)
    {
      // Actually apply the setting; note that some things don't need to be "applied"
      bool success = true;
      const auto it = _settingSetters.find(robotSetting);
      if (it != _settingSetters.end())
      {
        const auto validationFunc = it->second.validationFunction;
        if (validationFunc != nullptr)
        {
          success = (this->*(validationFunc))();
          if (!success)
          {
            LOG_ERROR("SettingsManager.ApplyRobotSetting.ValidateFunctionFailed", "Error attempting to apply %s setting",
                      RobotSetting_Name(robotSetting).c_str());
            return false;
          }
        }

        if (force || !it->second.isLatentApplication)
        {
          const auto applicationFunc = it->second.applicationFunction;
          if (applicationFunc != nullptr)
          {
            LOG_DEBUG("SettingsManager.ApplyRobotSetting", "Applying Robot Setting '%s'",
                      RobotSetting_Name(robotSetting).c_str());
            success = (this->*(applicationFunc))();
            if (success)
            {
              const auto &callbackSignal = it->second.callbackSignal;
              callbackSignal->emit();
            }
          }
        }
        else
        {
          success = RequestLatentSettingsUpdate(robotSetting);
        }

        if (!success)
        {
          LOG_ERROR("SettingsManager.ApplyRobotSetting.ApplyFunctionFailed", "Error attempting to apply %s setting",
                    RobotSetting_Name(robotSetting).c_str());
        }
      }
      return success;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ValidateSettingMasterVolume()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::master_volume);
      const auto &value = _currentSettings[key].asUInt();
      if (!external_interface::Volume_IsValid(value))
      {
        LOG_ERROR("SettingsManager.ValidateSettingMasterVolume.Invalid", "Invalid master volume value %i", value);
        return false;
      }
      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplySettingMasterVolume()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::master_volume);
      const auto &value = static_cast<external_interface::Volume>(_currentSettings[key].asUInt());
      const auto &volumeName = Volume_Name(value);
      LOG_INFO("SettingsManager.ApplySettingMasterVolume.Apply", "Setting robot master volume to %s", volumeName.c_str());

      _robot->GetAudioClient()->SetRobotMasterVolume(value);

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ValidateSettingEyeColor()
    {
      static const std::string &presetEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::eye_color);
      static const std::string &customEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::custom_eye_color);
      const Json::Value customEyeColor = _currentSettings[customEyeColorKey];
      const auto &isUsingCustomColor = customEyeColor[kCustomEyeColorEnabledKey].asBool();

      if (!isUsingCustomColor)
      {
        const auto &presetColor = _currentSettings[presetEyeColorKey].asUInt();
        if (!external_interface::EyeColor_IsValid(presetColor))
        {
          LOG_ERROR("SettingsManager.ApplySettingEyeColor.Invalid", "Invalid eye color value %i, setting eye color to TIP_OVER_TEAL", presetColor);
          bool ignoredDueToNoChange = false;
          SetRobotSetting(external_interface::RobotSetting::eye_color,
                                                           Json::Value(0),
                                                           true, ignoredDueToNoChange);
          return false;
        }
      }
      else
      {
        const std::string values[] = {kCustomEyeColorHueKey, kCustomEyeColorSaturationKey};
        const int8_t length = sizeof(values) / sizeof(values[0]);
        for (int8_t i = 0; i < length; i++)
        {
          const auto &key = values[i];
          const auto &value = customEyeColor[key].asFloat();
          if (value > 1 || value < 0)
          {
            LOG_ERROR("SettingsManager.ApplySettingEyeColor.Invalid", "Invalid custom %s value %f", key.c_str(), value);
            return false;
          }
        }
      }

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::SendFaceColor(float hue, float saturation, bool sendSaturation)
    {
      std::lock_guard<std::mutex> lock(_eyeColorMutex);
      if (_eyeColorOverrideActive)
      {
        return;
      }
      _robot->SendRobotMessage<RobotInterface::SetFaceHue>(hue);
      if (sendSaturation)
      {
        _robot->SendRobotMessage<RobotInterface::SetFaceSaturation>(saturation);
      }
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::SetEyeColorOverride(float hue, float saturation)
    {
      const float maxHue = Util::Clamp(hue, 0.0f, 1.0f);
      const float maxSat = Util::Clamp(saturation, 0.0f, 2.0f);

      std::lock_guard<std::mutex> lock(_eyeColorMutex);
      _eyeColorOverrideActive = true;
      _robot->SendRobotMessage<RobotInterface::SetFaceHue>(maxHue);
      _robot->SendRobotMessage<RobotInterface::SetFaceSaturation>(maxSat);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::ClearEyeColorOverride()
    {
      {
        std::lock_guard<std::mutex> lock(_eyeColorMutex);
        if (!_eyeColorOverrideActive)
        {
          return;
        }
        _eyeColorOverrideActive = false;
      }

      // Reapply eye color
      ApplyRobotSetting(external_interface::RobotSetting::eye_color, true);
      ApplyRobotSetting(external_interface::RobotSetting::custom_eye_color, true);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::IsEyeColorOverrideActive() const
    {
      std::lock_guard<std::mutex> lock(_eyeColorMutex);
      return _eyeColorOverrideActive;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplySettingCustomEyeColor()
    {
      static const std::string &customEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::custom_eye_color);
      const Json::Value customEyeColor = _currentSettings[customEyeColorKey];
      const auto &isUsingCustomColor = customEyeColor[kCustomEyeColorEnabledKey].asBool();
      float hue, saturation;
      if (isUsingCustomColor) {
        hue = customEyeColor[kCustomEyeColorHueKey].asFloat();
        saturation = customEyeColor[kCustomEyeColorSaturationKey].asFloat();
        LOG_INFO("SettingsManager.ApplySettingCustomEyeColor.Apply", "Setting custom eye color to Hue: %f, Sat: %f", hue, saturation);
        SendFaceColor(hue, saturation);
      }
      return true;
    }

    bool SettingsManager::ApplySettingEyeColor()
    {
      static const std::string &presetEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::eye_color);
      static const std::string &customEyeColorKey = RobotSetting_Name(external_interface::RobotSetting::custom_eye_color);
      const Json::Value customEyeColor = _currentSettings[customEyeColorKey];
      const auto &isUsingCustomColor = customEyeColor[kCustomEyeColorEnabledKey].asBool();

      if (isUsingCustomColor) {
        return true;
      }

      float hue, saturation;

      // stop the rainbow eyes thread if it's active
      if (_rainbowEyeThread.joinable())
      {
        _stopRainbowEyeThread.store(true, std::memory_order_release);
        _rainbowEyeCV.notify_all();
        _rainbowEyeThread.join();
        _rainbowEyeThread = std::thread();                             // Reset the thread object
        _stopRainbowEyeThread.store(false, std::memory_order_release); // Reset the flag for future use
      }

      // stop the rebuild eyes thread if it's active
      if (_rebuildEyeThread.joinable())
      {
        _stopRebuildEyeThread.store(true, std::memory_order_release);
        _rebuildEyeCV.notify_all();
        _rebuildEyeThread.join();
        _rebuildEyeThread = std::thread();                             // Reset the thread object
        _stopRebuildEyeThread.store(false, std::memory_order_release); // Reset the flag for future use
      }

      const std::string rainbowEyesStr = "RAINBOW_EYES";
      const std::string rebuildEyesStr = "REBUILD_EYES";
      const std::string mysteryEyesStr = "MYSTERY_EYES";
      const auto &value = _currentSettings[presetEyeColorKey].asUInt();
      const auto &eyeColorName = EyeColor_Name(static_cast<external_interface::EyeColor>(value));
      LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Setting robot eye color to %s", eyeColorName.c_str());

      // Start custom dynamic eye color functions

      // Wire - Rainbow Eyes
      // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
      if (eyeColorName == rainbowEyesStr)
      {
        LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Starting Rainbow Eyes thread");

        // only start the thread if it's not already running
        if (!_rainbowEyeThread.joinable())
        {
          _robot->SendRobotMessage<RobotInterface::SetFaceSaturation>(1.00);
          _rainbowEyeThread = std::thread([this]()
          {
            float hue = 0.0f;
            bool _inited = false;
            bool _useWireOSRainbowEyes = false;
            while (!_stopRainbowEyeThread.load(std::memory_order_acquire))
            {

              if (!_inited) {
                _useWireOSRainbowEyes = RebuildToggles::GetBool("wireOSRainbowEyes");
                _inited = true;
              }

              SendFaceColor(hue, 0.f, false);
              hue += _useWireOSRainbowEyes ? 0.01f : 0.001f;
              if (hue > 1.0f)
              {
                hue = 0.0f;
              }
              std::unique_lock<std::mutex> lock(_rainbowEyeMutex);
              _rainbowEyeCV.wait_for(lock, std::chrono::milliseconds(15), [this]() {
                return _stopRainbowEyeThread.load(std::memory_order_acquire);
              });

              // Check if "RAINBOW_EYES" is still active by checking the setting
              const std::string rainbowEyesStrInTh = "RAINBOW_EYES";
              const auto& eyeval = _currentSettings[presetEyeColorKey].asUInt();
              const auto& currentHueKey = EyeColor_Name(static_cast<external_interface::EyeColor>(eyeval));
              if (currentHueKey != rainbowEyesStrInTh)
              {
                LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Stopping Rainbow Eyes thread");
                _stopRainbowEyeThread.store(true, std::memory_order_release);
                break;
              }
            }
          });
        }

        return true;
      }

      // Emily - Rebuild Eyes (XMB eyes) :D
      // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
      else if (eyeColorName == rebuildEyesStr)
      {
        LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Starting Rebuild Eyes thread");

        // only start the thread if it's not already running
        if (!_rebuildEyeThread.joinable())
        {
          _rebuildEyeThread = std::thread([this]()
          {
            int8_t nextThirdHour = -1;
            bool gotTime = false;
            while (!_stopRebuildEyeThread.load(std::memory_order_acquire))
            {
              // Check if we have date/time yet or no
              if (!gotTime) {
                gotTime = OSState::getInstance()->IsWallTimeSynced();
              }

              const std::string hueName = "rebuildEyesHue";
              const std::string satName = "rebuildEyesSaturation";

              if ((RebuildToggles::GetFloat(hueName) == -1.f) && (RebuildToggles::GetFloat(satName) == -1.f)) {
                LOG_INFO("SettingsManager.RebuildEyes.CreateInitalFiles", "Creating inital files");
                RebuildToggles::SetFloat(nullptr, hueName, 0.1f);
                RebuildToggles::SetFloat(nullptr, satName, 0.1f);
                if ((RebuildToggles::GetFloat(hueName) != -1.f) &&
                    (RebuildToggles::GetFloat(satName) != -1.f)) {
                  LOG_INFO("SettingsManager.RebuildEyes.CreateInitalFiles", "Inital files created");
                } else {
                  LOG_ERROR("SettingsManager.RebuildEyes.CreateInitalFiles", "Failed to create inital files");
                }
              }

              const std::string eyesSaveFailed = "Failed to save values";
              const std::string eyesSaveSaving = "Saving rebuild eye colors";
              const std::string eyesSaveSuccess = "Current values saved";
              float adjustedSaturation = 0.5f;
              RebuildXMBColor color;

              if (gotTime) {
                // Get current date and time
                time_t now = time(nullptr);
                struct tm* timeinfo = localtime(&now);

                int8_t month = timeinfo->tm_mon + 1;  // 1-12
                int8_t day = timeinfo->tm_mday;       // 1-31
                int8_t hour = timeinfo->tm_hour;      // 0-23
                int8_t minute = timeinfo->tm_min;     // 0-59

                // Get XMB color for current date/time
                color = GetInterpolatedRebuildXMBColor(month, day, hour, minute);

                // Apply brightness to saturation (lower brightness = lower saturation)
                adjustedSaturation = color.saturation * GetRebuildXMBBrightnessForHour(hour, minute);;

                if (IsXray()) {
                  adjustedSaturation = adjustedSaturation + 0.15;
                }

                if (nextThirdHour < 0) {
                  nextThirdHour = (hour + 3) % 24;
                }

                if (nextThirdHour == hour &&
                  (RebuildToggles::GetFloat(hueName) != color.hue) &&
                  (RebuildToggles::GetFloat(satName) != adjustedSaturation))
                {
                  LOG_INFO("SettingsManager.RebuildEyes.3HourlySave", "%s", eyesSaveSaving.c_str());
                  nextThirdHour = (hour + 3) % 24;
                  RebuildToggles::SetFloat(nullptr, hueName, color.hue);
                  RebuildToggles::SetFloat(nullptr, satName, adjustedSaturation);
                  if ((RebuildToggles::GetFloat(hueName) == color.hue) &&
                      (RebuildToggles::GetFloat(satName) == adjustedSaturation)) {
                    LOG_INFO("SettingsManager.RebuildEyes.3HourlySave", "%s", eyesSaveSuccess.c_str());
                  } else {
                    LOG_ERROR("SettingsManager.RebuildEyes.3HourlySave", "%s", eyesSaveFailed.c_str());
                  }
                }
              }

              if (!gotTime &&
                (RebuildToggles::GetFloat(hueName) != -1.f) &&
                (RebuildToggles::GetFloat(satName) != -1.f))
              {
                adjustedSaturation = RebuildToggles::GetFloat(satName);
                color.hue = RebuildToggles::GetFloat(hueName);
                LOG_INFO("SettingsManager.RebuildEyes.Delay", "Doing Delay");
              }

              // Set the face color
              SendFaceColor(color.hue, adjustedSaturation);

              // Check if "REBUILD_EYES" is still active by checking the setting
              const std::string rebuildEyesStrInTh = "REBUILD_EYES";
              const auto& eyeval = _currentSettings[presetEyeColorKey].asUInt();
              const auto& currentHueKey = EyeColor_Name(static_cast<external_interface::EyeColor>(eyeval));
              if (currentHueKey != rebuildEyesStrInTh)
              {
                LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Stopping Rebuild Eyes thread");
                LOG_INFO("SettingsManager.RebuildEyes.SaveValues", "%s", eyesSaveSaving.c_str());
                RebuildToggles::SetFloat(nullptr, hueName, color.hue);
                RebuildToggles::SetFloat(nullptr, satName, adjustedSaturation);
                if ((RebuildToggles::GetFloat(hueName) == color.hue) &&
                    (RebuildToggles::GetFloat(satName) == adjustedSaturation)) {
                  LOG_INFO("SettingsManager.RebuildEyes.SaveValues", "%s", eyesSaveSuccess.c_str());
                } else {
                  LOG_ERROR("SettingsManager.RebuildEyes.SaveValues", "%s", eyesSaveFailed.c_str());
                }
                _stopRebuildEyeThread.store(true, std::memory_order_release);
                break;
              }
              // Refresh every 30 seconds
              std::unique_lock<std::mutex> lock(_rebuildEyeMutex);
              _rebuildEyeCV.wait_for(lock, std::chrono::seconds(30), [this]() {
                return _stopRebuildEyeThread.load(std::memory_order_acquire);
              });
            }
          });
        }

        return true;
      } else if (eyeColorName == mysteryEyesStr) {
        auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        int32_t randSeed = static_cast<int32_t>(seconds);
        srand(randSeed);

        hue = (rand() / (double)RAND_MAX) * 1.0;
        saturation = (rand() / (double)RAND_MAX) * (IsXray() ? 2.0 : 1.0);
      }
      // End custom dynamic eye colors
      else
      {
        LOG_INFO("SettingsManager.ApplySettingEyeColor.Apply", "Setting robot eye color to %s", eyeColorName.c_str());

        const auto &config = _robot->GetContext()->GetDataLoader()->GetEyeColorConfig();
        const auto &eyeColorData = config[eyeColorName];
        hue = eyeColorData["Hue"].asFloat();
        saturation = eyeColorData["Saturation"].asFloat();
        if (IsXray()) {
          saturation = saturation + 0.2;
        }
      }

      SendFaceColor(hue, saturation);

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ValidateSettingButtonWakeWord()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::button_wakeword);
      const auto &value = _currentSettings[key].asUInt();
      if (!external_interface::ButtonWakeWord_IsValid(value))
      {
        LOG_ERROR("SettingsManager.ApplySettingButtonWakeWord.Invalid", "Invalid button wake word value %i", value);
        return false;
      }

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplySettingButtonWakeWord()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::button_wakeword);
      const auto value = static_cast<external_interface::ButtonWakeWord>(_currentSettings[key].asUInt());
      bool isAlexa = false;
      switch (value)
      {
      default:
      case external_interface::BUTTON_WAKEWORD_HEY_VECTOR:
      {
        isAlexa = false;
      }
      break;
      case external_interface::BUTTON_WAKEWORD_ALEXA:
      {
        isAlexa = true;
      }
      break;
      }

      _robot->SendRobotMessage<RobotInterface::SetButtonWakeWord>(isAlexa);
      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ValidateSettingLocale()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::locale);
      const auto &value = _currentSettings[key].asString();
      if (!Anki::Util::Locale::IsValidLocaleString(value))
      {
        LOG_ERROR("SettingsManager.ValidateSettingLocale.Invalid",
                  "Invalid locale: %s", value.c_str());
        return false;
      }

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplySettingLocale()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::locale);
      const auto &value = _currentSettings[key].asString();
      DEV_ASSERT(_robot != nullptr, "SettingsManager.ApplySettingLocale.InvalidRobot");
      const bool success = _robot->SetLocale(value);
      if (!success)
      {
        LOG_ERROR("SettingsManager.ApplySettingLocale", "Error setting locale to %s", value.c_str());
        return false;
      }

      auto &robotHealthReporter = _robot->GetRobotHealthReporter();
      robotHealthReporter.OnSetLocale(value);

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplySettingTimeZone()
    {
#if defined(ANKI_PLATFORM_VICOS)
      static const std::string key = RobotSetting_Name(external_interface::RobotSetting::time_zone);
      const std::string value = _currentSettings[key].asString();

      std::vector<std::string> command;
      command.push_back("/usr/bin/sudo");
      command.push_back("/usr/sbin/set-timezone");
      command.push_back(value);
      const bool success = ExecCommand(command);
      if (!success)
      {
        LOG_ERROR("SettingsManager.ApplySettingTimeZone.TimeZoneError",
                  "Error setting time zone to %s ", value.c_str());
        return false;
      }

      auto &robotHealthReporter = _robot->GetRobotHealthReporter();
      robotHealthReporter.OnSetTimeZone(value);

      // Send message to mic system in anim process
      using namespace RobotInterface;
      // This message is 'overloaded' because we're running out of message tags
      static const bool kPlaceholder = false;
      const auto msg = EngineToRobot::CreateupdatedSettings(UpdatedSettings(SettingBeingChanged::SETTING_TIME_ZONE,
                                                                            kPlaceholder, value));
      _robot->SendMessage(std::move(msg));

#else
      LOG_INFO("SettingsManager.ApplySettingTimeZone.NotInWebots",
               "Applying time zone setting is not supported in webots");
#endif

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ValidateSettingDefaultLocation()
    {
      static const std::string &key = RobotSetting_Name(external_interface::RobotSetting::default_location);
      const auto &value = _currentSettings[key].asString();
      static const size_t kMaxDefaultLocationStringLen = 255;
      if (value.length() > kMaxDefaultLocationStringLen)
      {
        LOG_ERROR("SettingsManager.ValidateSettingDefaultLocation.Invalid",
                  "Default location string too long (length %zu)", value.length());
        return false;
      }

      return true;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::RequestLatentSettingsUpdate(const external_interface::RobotSetting setting)
    {
      bool success = false;

      // if we don't already have a request pending, or
      // if our current pending request hasn't been claimed yet, simply override it
      if (!IsSettingsUpdateRequestPending() || !_settingsUpdateRequest.isClaimed)
      {
        LOG_DEBUG("SettingsManager.RequestLatentSettingsUpdate", "Requesting update to setting '%s'",
                  RobotSetting_Name(setting).c_str());

        // create new request
        _settingsUpdateRequest =
            {
                .setting = setting,
                .tickRequested = BaseStationTimer::getInstance()->GetTickCount(),
                .isClaimed = false};

        _hasPendingSettingsRequest = success = true;
      }
      else
      {
        LOG_ERROR("SettingsManager.RequestLatentSettingsUpdate",
                  "Requesting to change setting '%s' while previous claimed request '%s' was pending",
                  RobotSetting_Name(setting).c_str(), RobotSetting_Name(_settingsUpdateRequest.setting).c_str());
      }

      return success;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::IsSettingsUpdateRequestPending() const
    {
      return _hasPendingSettingsRequest;
    }

    bool SettingsManager::IsSettingsUpdateRequestPending(const external_interface::RobotSetting setting) const
    {
      return IsSettingsUpdateRequestPending() && (setting == _settingsUpdateRequest.setting);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ClaimPendingSettingsUpdate(const external_interface::RobotSetting setting)
    {
      bool success = false;

      if (IsSettingsUpdateRequestPending(setting))
      {
        if (!_settingsUpdateRequest.isClaimed)
        {
          _settingsUpdateRequest.isClaimed = success = true;
        }
        else
        {
          LOG_ERROR("SettingsManager.ClaimPendingSettingsUpdate",
                    "Attempted to consume setting '%s', but setting was previously consumed",
                    RobotSetting_Name(setting).c_str());
        }
      }
      else
      {
        LOG_ERROR("SettingsManager.ClaimPendingSettingsUpdate",
                  "Attempted to consume setting '%s', but setting was not pending",
                  RobotSetting_Name(setting).c_str());
      }

      return success;
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ApplyPendingSettingsUpdate(const external_interface::RobotSetting setting, const bool clearRequest)
    {
      bool success = false;

      if (IsSettingsUpdateRequestPending(setting))
      {
        success = ApplyRobotSetting(setting, true);

        // if we were told to clear the request, or it has never been claimed, go ahead and clear it
        if (clearRequest || !_settingsUpdateRequest.isClaimed)
        {
          _hasPendingSettingsRequest = false;
        }
      }
      else
      {
        LOG_ERROR("SettingsManager.ApplyPendingSettingsUpdate",
                  "Attempted to apply latent setting '%s', but setting was not pending",
                  RobotSetting_Name(setting).c_str());
      }

      return success;
    }

#if defined(ANKI_PLATFORM_VICOS)
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    bool SettingsManager::ExecCommand(const std::vector<std::string> &args)
    {
      LOG_INFO("SettingsManager.ExecCommand", "Called with cmd: %s (and %i arguments)",
               args[0].c_str(), (int)(args.size() - 1));

      const pid_t pID = fork();
      if (pID == 0) // child
      {
        std::vector<char*> argv_child(args.size() + 1);

        for (size_t i = 0; i < args.size(); i++)
        {
          argv_child[i] = (char *)malloc(args[i].size() + 1);
          strcpy(argv_child[i], args[i].c_str());
        }
        argv_child[args.size()] = nullptr;

        execv(argv_child[0], argv_child.data());

        // We'll only get here if execv fails
        for (size_t i = 0; i < args.size() + 1; ++i)
        {
          free(argv_child[i]);
        }
        exit(0);
      }
      else if (pID < 0) // fail
      {
        LOG_INFO("SettingsManager.ExecCommand.FailedFork", "Failed fork!");
        return false;
      }
      else // parent
      {
        // Wait for child to complete so we can get an error code
        int status;
        pid_t w = TEMP_FAILURE_RETRY(waitpid(pID, &status, 0));
        if (w == -1)
        {
          return false;
        }
        if (!WIFEXITED(status))
        {
          return false;
        }
        LOG_INFO("SettingsManager.ExecCommand", "Status of forked child process is %i", status);
        return (WEXITSTATUS(status) == 0);
      }
      return true;
    }
#endif

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    void SettingsManager::DoJdocFormatMigration()
    {
      const auto jdocType = external_interface::JdocType::ROBOT_SETTINGS;
      const auto docFormatVersion = _jdocsManager->GetJdocFmtVersion(jdocType);
      const auto curFormatVersion = _jdocsManager->GetCurFmtVersion(jdocType);
      LOG_INFO("SettingsManager.DoJdocFormatMigration",
               "Migrating robot settings jdoc from format version %llu to %llu",
               docFormatVersion, curFormatVersion);
      if (docFormatVersion > curFormatVersion)
      {
        LOG_ERROR("SettingsManager.DoJdocFormatMigration.Error",
                  "Jdoc format version is newer than what victor code can handle; no migration possible");
        return;
      }

      // performing migration to a newer format version
      switch (curFormatVersion)
      {
      case 1:
        LOG_ERROR("SettingsManager.DoJdocFormatMigration.Error",
                  "Jdoc format version is older than it is supposed to");
        return;
      case 2:
        LOG_INFO("SettingsManager.DoJdocFormatMigration",
                 "No change required for migration to %llu format", curFormatVersion);
        break;

      default:
        LOG_ERROR("SettingsManager.DoJdocFormatMigration.Error",
                  "Jdoc format version %llu is not known", curFormatVersion);
        return;
      }

      // Now update the format version of this jdoc to the current format version
      _jdocsManager->SetJdocFmtVersionToCurrent(jdocType);
    }

  } // namespace Vector
} // namespace Anki
