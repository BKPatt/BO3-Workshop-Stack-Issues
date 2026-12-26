#include "script_residency.hpp"

#include <stdexcept>

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    script_residency::Store resident;
    const script_residency::Bytes fresh{0x10, 0, 0, 0, 0, 0, 0, 0};
    auto first = std::make_shared<script_residency::Bytes>(fresh);
    resident.retain(first);
    auto* old_stash = first->data();
    (*first)[1] = 0x7f; // Simulate the native linker resolving a VM-local operand.
    first.reset();

    auto second = std::make_shared<script_residency::Bytes>(fresh);
    resident.retain(second);
    check(second->data() != old_stash, "Reload aliases engine-linked storage");
    check(*second == fresh, "Reload inherited a previous VM's fixups");
    (*second)[1] = 0x24;
    check(old_stash[1] == 0x7f, "New linking changed a still-reachable native stash");
    resident.retain(second);
    check(resident.size() == 2 && resident.bytes() == 2 * fresh.size(), "Resident accounting is not by allocation");
    second.reset();
    resident.reserve(128);
    for (unsigned i = 0; i < 100; ++i) resident.retain(std::make_shared<script_residency::Bytes>(fresh));
    check(old_stash[1] == 0x7f, "Store growth invalidated an engine pointer");
    check(resident.size() == 102 && resident.bytes() == 102 * fresh.size(), "Resident growth was not measured");

    script_residency::Lineage lineage;
    auto adapter = std::make_shared<script_residency::Bytes>(fresh);
    (*adapter)[0] = 0x42;
    const auto basis = std::make_shared<const script_residency::Basis>(
        script_residency::Basis{"scripts/test/protocol.csc", "provider", "fresh-source-digest", fresh.data(), *adapter});
    resident.retain(adapter);
    lineage.record({{adapter, basis}});
    (*adapter)[1] = 0xcc;
    check(lineage.find(adapter->data(), basis->name, basis->provider)->bytes[1] == 0,
        "Native linkage mutated the immutable adapter checkpoint");
    check(!lineage.find(adapter->data(), "scripts/other.csc", basis->provider) &&
        !lineage.find(adapter->data(), basis->name, "other"), "Lineage crossed script/provider ownership");
    check(!lineage.find(fresh.data(), basis->name, basis->provider), "Original source inherited an adapter by name");
    for (unsigned pass = 0; pass < 10; ++pass) {
        // Each general pass starts at the same adapted checkpoint. It must
        // neither revert the adapter nor compound last pass's includes.
        const auto selected = lineage.find(adapter->data(), basis->name, basis->provider);
        check(selected == basis && selected->bytes[0] == 0x42 && selected->bytes.size() == fresh.size(),
            "Later pass lost its adapter or replayed a composed output");
        auto composed = std::make_shared<script_residency::Bytes>(selected->bytes);
        composed->push_back(0x99);
        resident.retain(composed);
        lineage.record({{composed, selected}});
        (*composed)[1] = 0xdd;
        adapter = composed;
    }
    auto pending = std::make_shared<script_residency::Bytes>(fresh);
    check(lineage.bytes() == fresh.size(), "Reload checkpoints duplicated their immutable input");
    resident.retain(pending);
    const auto count = lineage.size();
    bool refused = false;
    try { lineage.record({{pending, basis}, {adapter, {}}}); }
    catch (const std::runtime_error&) { refused = true; }
    check(refused && lineage.size() == count && !lineage.find(pending->data(), basis->name, basis->provider),
        "Failed paired transform partially published lineage");
    lineage.clear();
    check(!lineage.find(adapter->data(), basis->name, basis->provider) && old_stash[1] == 0x7f,
        "Retiring planner metadata changed resident native buffers");
}
