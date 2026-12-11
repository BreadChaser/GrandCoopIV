#pragma once

#include "sync_policies.hpp"

namespace gciv::policy {

// PedBatch carries one component per mission ped. Cycling the components lets
// a late join or a lost datagram recover without changing the packet layout.
class MissionPedOutfit {
public:
    static constexpr size_t kComponentCount = WardrobeCodec::kCompCount;

    struct Component {
        uint8_t drawable = 0;
        uint8_t texture = 0;
    };

    void Observe(uint32_t model, uint32_t sequence, const uint8_t (&sample)[3]) {
        const size_t index = static_cast<size_t>(sample[0]) - 1u;
        if (model == 0 || index >= kComponentCount) return;
        const bool newest = modelOrder_.Accept(sequence);
        if (model != model_) {
            if (!newest) return;
            if (model_ != 0) {
                replacedModel_ = true;
                modelSince_ = sequence;
            }
            model_ = model;
            for (auto& slot : slots_) slot = {};
        }
        if (replacedModel_ && TimeDiffMs(sequence, modelSince_) < 0) return;
        auto& slot = slots_[index];
        if (!slot.order.Accept(sequence)) return;
        if (!slot.known || slot.value.drawable != sample[1] || slot.value.texture != sample[2]) {
            slot.value = {sample[1], sample[2]};
            slot.known = true;
            slot.dirty = true;
        }
    }

    void OnSpawn() {
        for (auto& slot : slots_) slot.dirty = slot.known;
    }

    const Component* Pending(uint32_t model, size_t index) const {
        return model == model_ && slots_[index].dirty ? &slots_[index].value : nullptr;
    }

    void MarkApplied(size_t index) { slots_[index].dirty = false; }

private:
    struct Slot {
        LatestSequence order;
        Component value;
        bool known = false;
        bool dirty = false;
    };

    uint32_t model_ = 0;
    uint32_t modelSince_ = 0;
    bool replacedModel_ = false;
    LatestSequence modelOrder_;
    Slot slots_[kComponentCount]{};
};

} // namespace gciv::policy
