#pragma once

#include "HumanHead.h"
#include "HumanTorso.h"
#include "HumanUpperExtremities.h"
#include "HumanLowerExtremities.h"
#include "HumanPhysiologicalEffects.h"

class Body
{
    HumanHead  mHead;
    HeadStatus mHeadStatus;

    HumanTorso  mTorso;
    TorsoStatus mTorsoStatus;

    HumanUpperExtremities  mUpperExtem;
    UpperExtremitiesStatus mUpperExtremitiesStatus;

    HumanLowerExtremities  mLowerExtremities;
    LowerExtremitiesStatus mLowerExtremitiesStatus;
};

struct BodyStatus
{
    Pain       mPain;      //Total pain and effects it is causing;
    Hydrate     mDehydration; //Ability to convert sugars
    float mHeatExhaustion;      // Salt and fluid lose
    float mHeatStroke;         // Core temp to high.
    Blood      mBlood;     //How much blood you have left and how toxic it is
    Bleeding   mBleeding;  //How quickly you are losing blood
    Concussion mConcusion; //
    Sight      mSight;
    Voice      mVoice;
    Starve     mStarve;
    float mHypothermia 
    float mFrostbite;
    float mAlcohol;
    float mDrugs;
    float mPoison;
    float mSepsis; // Infection;
    float mRabies; // Virus the kills brain;
    float mTetanus; // stiffens muscles
    float mPneumonia; // caughing and weak lungs.
    float mBotulism; // Toxin from bad food.


};
