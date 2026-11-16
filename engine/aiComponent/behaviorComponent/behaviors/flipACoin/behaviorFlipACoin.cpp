/**
 * File: BehaviorFlipACoin.cpp
 *
 * Author: Emily Modder
 * Created: 2026-11-16
 *
 * Description: Behavior which powers off or reboots the robot on a vc
 *
 * Copyright: Victor-Rebuild, 2026
 *
 **/


#include "engine/aiComponent/behaviorComponent/behaviors/flipACoin/behaviorFlipACoin.h"

#include "aiComponent/behaviorComponent/behaviorContainer.h"
#include "cannedAnimLib/cannedAnims/cannedAnimationContainer.h"
#include "clad/robotInterface/messageEngineToRobot.h"
#include "clad/robotInterface/messageRobotToEngine.h"
#include "engine/actions/animActions.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/aiComponent/behaviorComponent/userIntentComponent.h"
#include "engine/aiComponent/behaviorComponent/userIntents.h"
#include "engine/components/dataAccessorComponent.h"
#include "util/logging/logging.h"
#include <cstdlib>

namespace Anki {
namespace Vector {

namespace{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorFlipACoin::InstanceConfig::InstanceConfig(const Json::Value& config)
{
  const std::string debugName = "BehaviorFlipACoin.InstanceConfig.MissingKey. ";
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorFlipACoin::DynamicVariables::DynamicVariables()
: waitingForAnimationCallback(false)
, timeLastPowerAnimStopped_ms(0)
, shouldStartPowerOffAnimaiton(false)
, isShutdown(false)
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorFlipACoin::BehaviorFlipACoin(const Json::Value& config)
: ICozmoBehavior(config)
, _iConfig(config)
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorFlipACoin::~BehaviorFlipACoin()
{
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::InitBehavior()
{
  auto& BC = GetBEI().GetBehaviorContainer();

  BC.FindBehaviorByIDAndDowncast( BEHAVIOR_ID(DefaultTextToSpeechLoop),
                                  BEHAVIOR_CLASS(TextToSpeechLoop),
                                  _iConfig.ttsBehavior );

}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFlipACoin::WantsToBeActivatedBehavior() const
{
  // auto& uic = GetBehaviorComp<UserIntentComponent>();
  // return uic.IsUserIntentPending(USER_INTENT(victor_reboot)) || uic.IsUserIntentPending(USER_INTENT(victor_shutdown)) || uic.IsUserIntentPending(USER_INTENT(victor_shutdown_satisfied));
  return true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const
{
  modifiers.behaviorAlwaysDelegates = false;
  modifiers.wantsToBeActivatedWhenOffTreads = true;
  modifiers.wantsToBeActivatedWhenOnCharger = true;
  modifiers.wantsToBeActivatedWhenCarryingObject = true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::GetAllDelegates(std::set<IBehavior*>& delegates) const
{
  delegates.insert(_iConfig.ttsBehavior.get());
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::OnBehaviorActivated()
{
  // UserIntentComponent& uic = GetBehaviorComp<UserIntentComponent>();
  // UserIntentPtr intentDataReboot   = uic.GetUserIntentIfActive(USER_INTENT(victor_reboot));
  // UserIntentPtr intentDataShutdown = uic.GetUserIntentIfActive(USER_INTENT(victor_shutdown));
  // UserIntentPtr intentDataShutdownSatisfied = uic.GetUserIntentIfActive(USER_INTENT(victor_shutdown_satisfied));

  // reset dynamic variables
  _dVars = DynamicVariables();

  // if (intentDataShutdown || intentDataShutdownSatisfied) {
  //   _dVars.isShutdown = true;
  // } else if (intentDataReboot) {
  //   _dVars.isShutdown = false;
  // }

  // if (intentDataShutdownSatisfied) {
    TransitionToCharger();
  // }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::AlwaysHandleInScope(const RobotToEngineEvent& event)
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFlipACoin::TransitionToCharger()
{
  auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  unsigned int randSeed = static_cast<unsigned int>(milliseconds);
  srand(randSeed);
  bool isHeads = rand() % 1;
  _iConfig.ttsBehavior->SetTextToSay( isHeads ? "Flipped Heads" : "Flipped Tails" );

  DelegateIfInControl(_iConfig.ttsBehavior.get(), [this]() {
    CancelSelf();
  });
}

}
}
