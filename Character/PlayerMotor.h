#pragma once

#include "Math/Vector3f.h"

#include <cstdint>

namespace Dark
{
    enum class PlayerMoveState : uint8_t
    {
        Grounded = 0,
        Jumping,
        Falling,
        Swimming,
        Dodge,
        Crouch,
        WallRun,
        Hang,
    };

    // How a swimmer is presented. None covers dry ground and a wadable bed.
    enum class SwimPosture : uint8_t
    {
        None = 0,
        Diving,
        Horizontal,
        Treading,
        Standing,
    };

    enum class MoveCardinal : uint8_t
    {
        None = 0,
        Forward,
        Back,
        Left,
        Right,
    };

    struct PlayerMotorSettings
    {
        float walkSpeed           = 3.6f;
        float crouchSpeed         = 1.6f; // slower than walkSpeed
        float crouchDrop          = 0.26f; // root lowers this far; the crouch clip folds the legs up by the same amount
        float sprintSpeed         = 7.0f;
        float swimSpeed           = 5.0f;
        float airSpeed            = 1.2f;  // extra speed you can add along wish while airborne
        float airAccel            = 12.0f; // units/s^2 of air steering
        float acceleration        = 0.0f;  // m/s^2 toward walk, crouch, and sprint on the ground. 0 snaps. Dodge and swim ignore it.
        float gravity             = 24.0f;
        float maxFallSpeed        = 55.0f; // terminal speed; falling never exceeds this
        float jumpSpeed           = 12.0f;
        float doubleJumpSpeed     = 16.0f; // higher than jumpSpeed
        float doubleJumpWindow    = 0.28f; // second keystroke must arrive within this of first jump
        float doubleJumpMinDelay  = 0.05f; // must be a distinct second press
        float coyoteTime          = 0.10f;
        float jumpBuffer          = 0.12f;
        float dodgeTapWindow      = 0.15f; // second press of the same direction must land within this
        float dodgeDuration       = 0.50f;
        float dodgeSpeed          = 10.0f; // planar burst, faster than sprint
        float dodgeAnimSpeed      = 2.0f;  // locomotion clip playback while dodging
        float stepDown            = 0.55f;
        float groundOffset        = 0.5f;
        float swimOffset          = 0.35f;
        float swimDepth           = 1.0f;  // still column deeper than this starts a swim
        float swimHipDrop         = 0.05f; // horizontal hips under the still level
        float treadHipDrop        = 0.20f; // upright tread, chest in the water
        float diveSeconds         = 0.45f;
        float standSeconds        = 0.50f;
        float strokeBlendSeconds  = 0.20f;
        float swimWish            = 0.20f; // planar wish past this keeps the stroke flat
        float enterWaterDepth     = 0.25f; // unused; swimDepth is the column test
        float leaveWaterHeight    = 0.35f; // unused; leaving swim is a column under swimDepth
        float wallReach           = 0.7f;
        float wallJumpUp          = 9.0f;
        float wallJumpOut         = 6.0f;
        float wallJumpCooldown    = 0.3f;
        float wallRunSpeed        = 4.5f;
        float handReach           = 1.9f;
        float staminaRegen        = 0.35f;
        float wallRunDrain        = 0.45f; // moving up the face
        float wallSlideDrain      = 0.12f; // sideways or down
        float hangDrain           = 0.03f; // still on the face, or hanging at a lip
        float wallJumpCost        = 0.12f;
        float diveSpeed           = 2.2f;
        float surfaceSpeed        = 2.8f;
        float floatSpeed          = 0.4f;
        float underwaterSwimScale = 0.75f;
        float submergeDepth       = 1.3f;
        float plungeScale         = 0.08f;
        float breathSeconds       = 20.0f;
        float breathRegen         = 0.5f;
        float leapDepth           = 0.3f;
        float waterLeapSpeed      = 9.0f;
        float slideMinWallXZ      = 0.5f;
    };

    struct PlayerMotorInput
    {
        Math::Vector3f wish{ Math::Vect3f::ZERO };
        bool           sprint           = false;
        bool           crouch           = false; // held; grounded only, and it wins over sprint
        bool           jumpPressed      = false; // edge this tick
        bool           jumpHeld         = false;
        bool           climbPressed     = false; // interact edge; starts a climb up or down a wall
        bool           allowDoubleJump  = true;
        bool           allowJumpBuffer  = true; // land/coyote/grounded consume of m_jumpBuffer
        float          airControlScale  = 1.0f; // multiplies airSpeed/airAccel in applyAirControl
        float          speedScale       = 1.0f; // multiplies walk/sprint/swim/airSpeed/airAccel; clamped [0, 1]
        float          runScale         = 1.0f; // walk + sprint only, clamped [1, 1.20]
        float          swimScale        = 1.0f; // swimSpeed only, clamped [1, 1.25]
        float          jumpScale        = 1.0f; // jumpSpeed + doubleJumpSpeed only, clamped [1, 1.15]
        bool           allowDodge       = true;
        MoveCardinal   dodgeTap         = MoveCardinal::None; // direction key edge this frame
        Math::Vector3f dodgeTapWish{ Math::Vect3f::ZERO };    // world XZ of that edge
    };

    struct PlayerMotorResult
    {
        bool jumped       = false;
        bool doubleJumped = false;
        bool landed       = false;  // airborne -> ground
        float landSpeed   = 0.0f;   // vertical m/s at that landing. Negative is downward. A climb leaves this at 0.
        bool splashed     = false;  // entered water
        bool stood        = false;  // left swim onto a wadable bed this tick
        bool dodged       = false;  // entered Dodge this tick
        bool climbed      = false;
        bool leapt        = false;
    };

    struct PlayerGroundQuery
    {
        float (*heightAt)(void* user, float x, float z) = nullptr;
        void* user                                      = nullptr;
        float waterY                                    = 0.0f;
        bool (*wallAt)(void* user, const Math::Vector3f& from, const Math::Vector3f& dir, float maxDist, float& outDist) = nullptr;
        bool (*ledgeAt)(void* user, float x, float z, float fromY, float& outTopY)                                   = nullptr;
        void* wallUser                                                                                              = nullptr;
    };

    // A wall the player can mount with the interact button.
    struct ClimbGrab
    {
        bool           valid     = false;
        bool           downward  = false; // standing on the lip, so the climb starts down the face
        Math::Vector3f wallDir{ 0.0f, 0.0f, 1.0f };
        Math::Vector3f point{ 0.0f, 0.0f, 0.0f }; // face point for the prompt
    };

    // Possessed-body locomotion: ground, swim, jump, and a timed double jump.
    class PlayerMotor
    {
    public:
        explicit PlayerMotor(PlayerMotorSettings settings = {});

        const PlayerMotorSettings& settings() const { return m_settings; }
        PlayerMotorSettings&       settings() { return m_settings; }
        PlayerMoveState            state() const { return m_state; }
        const Math::Vector3f&      velocity() const { return m_velocity; }
        bool                       didFirstJump() const { return m_didFirstJump; }
        bool                       didDoubleJump() const { return m_didDoubleJump; }
        float                      airTime() const { return m_airTime; }
        float                      coyoteLeft() const { return m_coyote; }
        float                      dodgeTimeLeft() const { return m_dodgeLeft; }
        const Math::Vector3f&      dodgeWish() const { return m_dodgeWish; }
        float                      stamina() const { return m_stamina; }
        float                      ledgeY() const { return m_ledgeY; }
        const Math::Vector3f&      wallDir() const { return m_wallDir; }
        float                      depth() const { return m_depth; }
        float                      breath() const { return m_breath; }
        bool                       submerged() const { return m_state == PlayerMoveState::Swimming && m_depth >= m_settings.submergeDepth; }
        SwimPosture                posture() const { return m_posture; }
        float                      swimPose() const { return m_pose; } // 0 upright, 1 flat
        bool                       swimPushing() const { return m_pushing; }
        float                      crouchOffset() const { return m_crouchBlend * m_settings.crouchDrop; }

        void reset();
        void clearJumpBuffer();
        void setHorizontalVelocity(float x, float z);
        // A solid stopped the body's rise. Upward speed is lost and a jump becomes a fall.
        void stopRising();
        void restoreProgress(PlayerMoveState state, const Math::Vector3f& velocity, float airTime, float coyote, bool didFirstJump, bool didDoubleJump, float dodgeLeft, const Math::Vector3f& dodgeWish)
        {
            m_state         = state;
            m_velocity      = velocity;
            m_airTime       = airTime;
            m_coyote        = coyote;
            m_didFirstJump  = didFirstJump;
            m_didDoubleJump = didDoubleJump;
            m_dodgeLeft     = dodgeLeft;
            m_dodgeWish     = dodgeWish;
            m_crouchBlend   = (state == PlayerMoveState::Crouch) ? 1.0f : 0.0f;
        }

        // Climb is separate so the older restoreProgress callers do not reset stamina.
        void restoreClimb(float stamina, float ledgeY, const Math::Vector3f& wallDir)
        {
            if (!(stamina >= 0.0f))
                stamina = 0.0f;
            else if (stamina > 1.0f)
                stamina = 1.0f;
            m_stamina = stamina;
            m_ledgeY  = ledgeY;
            m_wallDir = wallDir;
        }

        PlayerMotorResult tick(Math::Vector3f& position, const PlayerMotorInput& in, float dt, const PlayerGroundQuery& ground);

        // Beside a face, or on top of one within about a metre of the lip. Empty when already climbing.
        ClimbGrab findClimbGrab(const PlayerGroundQuery& ground, const Math::Vector3f& position) const;

    private:
        float sampleGround(const PlayerGroundQuery& ground, float x, float z) const;
        bool  columnDeep(float groundY, float waterY) const;
        bool  columnShallow(float groundY, float waterY) const;
        void  clearSwimPose();
        void  beginStand(const Math::Vector3f& position);
        void  swimFrame(Math::Vector3f& position, const PlayerMotorInput& in, float dt, const PlayerGroundQuery& ground, bool slide);
        float standHeight(float feetY, float dt);
        void  moveHorizontal(Math::Vector3f& position, Math::Vector3f wish, float speed, float dt, float acceleration);
        void  applyAirControl(const Math::Vector3f& wish, float dt, float airControlScale);
        void  enterGrounded(Math::Vector3f& position, float groundY);
        void  enterSwim(Math::Vector3f& position, float waterY);
        void  beginJump(float jumpScale, PlayerMotorResult& result);
        void  beginFalling();
        void  applyGravity(float dt);
        void  noteDodgeTap(const PlayerMotorInput& in, PlayerMotorResult& result);
        bool  tryDoubleJump(bool jumpPressed, bool allowDoubleJump, float jumpScale, PlayerMotorResult& result);
        bool  findWall(const PlayerGroundQuery& ground, const Math::Vector3f& position, const Math::Vector3f& dir, float reach, float& dist) const;
        bool  findLedge(const PlayerGroundQuery& ground, const Math::Vector3f& position, const Math::Vector3f& dir, float wallDist, float& topY) const;
        bool  nearestWall(const PlayerGroundQuery& ground, const Math::Vector3f& position, const Math::Vector3f& wish, Math::Vector3f& dir) const;
        bool  shoulderOnFace(const PlayerGroundQuery& ground, const Math::Vector3f& position, const Math::Vector3f& side, float centerDist, float reach) const;
        bool  releasedByCorner(const PlayerGroundQuery& ground, const Math::Vector3f& position, const Math::Vector3f& wish, Math::Vector3f& shove) const;
        bool  alignWallFace(const PlayerGroundQuery& ground, const Math::Vector3f& position);
        void  slideOnWall(Math::Vector3f& position, const Math::Vector3f& wish, float dt, float intoScale, const PlayerGroundQuery& ground);
        void  leaveWall(Math::Vector3f& position, const Math::Vector3f& shove);
        void  wallJump(const Math::Vector3f& awayFromWall, PlayerMotorResult& result);
        void  enterWallRun(const Math::Vector3f& dir);
        void  beginClimb(Math::Vector3f& position, const ClimbGrab& grab);
        float wallDrainRate(float into, float along) const;
        void  climbOnto(Math::Vector3f& position, float topY, const PlayerGroundQuery& ground, PlayerMotorResult& result);
        void  tickWall(Math::Vector3f& position, const PlayerMotorInput& in, float dt, const PlayerGroundQuery& ground, PlayerMotorResult& result);
        void  approachCrouch(float dt);

        PlayerMotorSettings m_settings;
        PlayerMoveState     m_state          = PlayerMoveState::Grounded;
        Math::Vector3f      m_velocity       = Math::Vector3f{ 0.0f, 0.0f, 0.0f };
        float               m_airTime        = 0.0f;
        float               m_coyote         = 0.0f;
        float               m_jumpBuffer     = 0.0f;
        bool                m_didFirstJump   = false;
        bool                m_didDoubleJump  = false;
        bool                m_pendingDouble  = false;
        MoveCardinal        m_lastTap        = MoveCardinal::None;
        float               m_tapAge         = 1.0f;
        float               m_crouchBlend    = 0.0f;
        float               m_dodgeLeft      = 0.0f;
        Math::Vector3f      m_dodgeWish{ 0.0f, 0.0f, 0.0f };
        float               m_stamina        = 1.0f;
        float               m_wallCooldown   = 0.0f;
        float               m_ledgeY         = 0.0f;
        Math::Vector3f      m_wallDir{ 0.0f, 0.0f, 0.0f };
        bool                m_autoDescend    = false;
        float               m_depth          = 0.0f;
        float               m_breath         = 1.0f;
        SwimPosture         m_posture        = SwimPosture::None;
        float               m_pose           = 0.0f;
        float               m_diveLeft       = 0.0f;
        float               m_diveFromY      = 0.0f;
        float               m_standLeft      = 0.0f;
        float               m_standFromY     = 0.0f;
        float               m_standPose0     = 0.0f;
        bool                m_pushing        = false;
    };

    // Planar speed in m/s. Non-positive acceleration snaps to desired so a missing tune keeps the old step.
    inline float approachSpeed(float current, float desired, float acceleration, float dt)
    {
        if (desired < 0.0f)
            desired = 0.0f;
        if (!(acceleration > 0.0f) || !(dt > 0.0f))
            return desired;
        const float delta = desired - current;
        const float step  = acceleration * dt;
        if (delta > step)
            return current + step;
        if (delta < -step)
            return current - step;
        return desired;
    }

    inline MoveCardinal moveCardinalFromEdges(bool forward, bool back, bool left, bool right)
    {
        const int count = (forward ? 1 : 0) + (back ? 1 : 0) + (left ? 1 : 0) + (right ? 1 : 0);
        if (count != 1)
            return MoveCardinal::None;
        if (forward)
            return MoveCardinal::Forward;
        if (back)
            return MoveCardinal::Back;
        if (left)
            return MoveCardinal::Left;
        return MoveCardinal::Right;
    }

    inline Math::Vector3f moveCardinalWish(MoveCardinal dir, const Math::Vector3f& forward, const Math::Vector3f& right)
    {
        switch (dir)
        {
        case MoveCardinal::Forward: return Math::Vector3f{ forward.x, 0.0f, forward.z };
        case MoveCardinal::Back:    return Math::Vector3f{ -forward.x, 0.0f, -forward.z };
        case MoveCardinal::Right:   return Math::Vector3f{ right.x, 0.0f, right.z };
        case MoveCardinal::Left:    return Math::Vector3f{ -right.x, 0.0f, -right.z };
        case MoveCardinal::None:    break;
        }
        return Math::Vector3f{ 0.0f, 0.0f, 0.0f };
    }

} // namespace Dark
