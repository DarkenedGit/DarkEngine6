#include <gtest/gtest.h>

#include "AI/HsmGraph.h"
#include "AI/HsmMachine.h"
#include "AI/HsmState.h"

#include <memory>
#include <string>
#include <vector>

using namespace Dark;

namespace
{
    HsmGraphDef twoStateGraph()
    {
        HsmGraphDef def;
        def.name   = "cycle";
        def.root   = "A";
        def.events = { { "Go", 10 } };
        return def;
    }
} // namespace

TEST(HsmCycle, ParentCycleIsRejectedAtBuild)
{
    HsmGraphDef def = twoStateGraph();
    def.states      = { { "A", "B" }, { "B", "A" } };
    HsmGraphInstance g;
    EXPECT_FALSE(g.build(def));
    EXPECT_FALSE(g.start());
}

TEST(HsmCycle, ThreeStateParentCycleIsRejected)
{
    HsmGraphDef def = twoStateGraph();
    def.root        = "Root";
    def.states      = { { "Root", "" }, { "A", "C" }, { "B", "A" }, { "C", "B" } };
    HsmGraphInstance g;
    EXPECT_FALSE(g.build(def));
}

TEST(HsmCycle, BaseCycleIsRejectedAtBuild)
{
    HsmGraphDef def = twoStateGraph();
    def.root        = "Root";
    def.states      = { { "Root", "", "A" }, { "A", "Root", "", "B" }, { "B", "Root", "", "A" } };
    def.transitions = { { { "A" }, "B", "Go" } };
    HsmGraphInstance g;
    EXPECT_FALSE(g.build(def));
}

TEST(HsmCycle, OverDeepNestingIsRejected)
{
    HsmGraphDef def = twoStateGraph();
    def.root        = "S0";
    const int n     = AI::kMaxHsmDepth + 2;
    for (int i = 0; i < n; ++i)
    {
        HsmStateDef st;
        st.name = "S" + std::to_string(i);
        if (i > 0)
            st.parent = "S" + std::to_string(i - 1);
        def.states.push_back(st);
    }
    HsmGraphInstance g;
    EXPECT_FALSE(g.build(def));
}

TEST(HsmCycle, NestingAtTheLimitStillBuildsAndStarts)
{
    HsmGraphDef def = twoStateGraph();
    def.root        = "S0";
    for (int i = 0; i <= AI::kMaxHsmDepth; ++i)
    {
        HsmStateDef st;
        st.name = "S" + std::to_string(i);
        if (i > 0)
            st.parent = "S" + std::to_string(i - 1);
        def.states.push_back(st);
    }
    HsmGraphInstance g;
    ASSERT_TRUE(g.build(def));
    EXPECT_TRUE(g.start());
}

TEST(HsmCycle, SetParentRefusesACycleInCode)
{
    AI::HsmState a("A");
    AI::HsmState b("B");
    AI::HsmState c("C");
    b.setParent(&a);
    c.setParent(&b);
    a.setParent(&c);
    EXPECT_EQ(a.parent(), nullptr);
    a.setParent(&a);
    EXPECT_EQ(a.parent(), nullptr);

    AI::HsmMachine m;
    m.setRoot(&a);
    EXPECT_TRUE(m.start());
    EXPECT_TRUE(m.isIn(&c));
}

TEST(HsmCycle, SetBaseRefusesACycleInCode)
{
    AI::HsmState a("A");
    AI::HsmState b("B");
    AI::HsmState c("C");
    a.setBase(&b);
    b.setBase(&c);
    c.setBase(&a);
    EXPECT_EQ(c.base(), nullptr);
    EXPECT_EQ(a.base(), &b);
}
