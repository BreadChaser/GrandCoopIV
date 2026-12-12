#include "shared/conversation_policy.hpp"

#include <cassert>
#include <cstdio>

using gciv::policy::ConversationAbortBoundary;
using gciv::policy::ConversationAssembly;
using gciv::policy::ConversationPlaybackOwner;

static void TestReorderedAborts() {
    ConversationAbortBoundary aborts;
    ConversationPlaybackOwner owner;
    ConversationAssembly pending;
    owner.Record(10, 123, 0);
    assert(pending.OnHeader(11, false, true, false, 0, 3, 100, true));
    pending.MarkPlaybackStarted(0);
    assert(pending.OnCue(11, 1, 200));
    assert(pending.HasResumeCue(201));

    // The replacement's abort beats both its header and the old abort.
    assert(aborts.OnAbort(12, pending, owner.Id()));
    assert(pending.convId == 0 && !pending.HasResumeCue(202));
    assert(!aborts.OnAbort(11, pending, owner.Id()));
    assert(!aborts.OnAbort(12, pending, owner.Id()));
    assert(!aborts.Allows(11) && !aborts.Allows(12));
    assert(aborts.Allows(13));

    // Native speech changed while the abort was in transit.
    assert(!owner.Observe(456, 0));
    assert(!aborts.OnAbort(13, pending, owner.Id()));
}

static void TestLateCueAfterInterruption() {
    ConversationAbortBoundary aborts;
    ConversationAssembly dialogue;
    assert(dialogue.OnCue(21, 2, 100));
    assert(dialogue.OnHeader(21, false, true, false, 0, 6, 101, true));
    assert(!aborts.OnAbort(20, dialogue, 21));
    assert(dialogue.convId == 21 && dialogue.FirstPlaybackLine() == 2);
    dialogue.MarkPlaybackStarted(dialogue.FirstPlaybackLine());
    assert(!dialogue.HasResumeCue(102));
    assert(dialogue.OnCue(21, 3, 200));
    assert(!dialogue.OnCue(21, 3, 1399));
    assert(!dialogue.HasResumeCue(1400));
    assert(dialogue.OnCue(21, 5, 1500));
    assert(!dialogue.OnCue(21, 4, 1501));
    assert(dialogue.HasResumeCue(1502) && dialogue.FirstPlaybackLine() == 5);
    dialogue.PrepareResume();
    dialogue.MarkPlaybackStarted(5);
    assert(!dialogue.HasResumeCue(1503));
}

static void TestSequenceWrap() {
    ConversationAbortBoundary aborts;
    ConversationAssembly pending;
    assert(!aborts.OnAbort(0, pending, 1) && !aborts.Allows(0));
    assert(aborts.OnAbort(UINT32_MAX, pending, UINT32_MAX));
    assert(aborts.Allows(1));
    assert(aborts.OnAbort(1, pending, UINT32_MAX));
    assert(!aborts.Allows(UINT32_MAX));
    assert(!aborts.OnAbort(UINT32_MAX, pending, 1));
    aborts = {};
    assert(aborts.Allows(1));
}

int main() {
    TestReorderedAborts();
    TestLateCueAfterInterruption();
    TestSequenceWrap();
    std::puts("Conversation recovery tests passed");
}
