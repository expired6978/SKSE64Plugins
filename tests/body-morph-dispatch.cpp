#include "BodyMorphDispatchPolicy.h"

#include <cassert>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	struct TrackingMutex
	{
		void lock()
		{
			assert(!locked);
			locked = true;
		}

		void unlock()
		{
			assert(locked);
			locked = false;
		}

		bool locked{ false };
	};
}

int main()
{
	using SKEE::BodyMorphDispatch::FindDirectShape;
	using Shapes = std::unordered_map<std::string, unsigned>;

	const Shapes empty;
	assert(FindDirectShape(empty, "Armor001") == empty.end());

	const Shapes renamedAttachment{ { "Armor001", 996 } };
	assert(FindDirectShape(renamedAttachment, " (5802947A)[0]/ (5802947B) [50%]")->first == "Armor001");

	const Shapes multiple{ { "Armor001", 996 }, { "Armor001_1", 3485 } };
	assert(FindDirectShape(multiple, "Armor001")->second == 996);
	assert(FindDirectShape(multiple, "Armor001_1")->second == 3485);
	assert(FindDirectShape(multiple, " (5802947A)[0]/ (5802947B) [50%]") == multiple.end());

	using SKEE::BodyMorphDispatch::SnapshotBinding;
	using SKEE::BodyMorphDispatch::SnapshotMatches;
	using SKEE::BodyMorphDispatch::UploadSizeMatches;
	const SnapshotBinding baseline{ 1, 2, 3, 0x100, 997, 2, 31904 };
	assert(SnapshotMatches(baseline, baseline, 31904));
	assert(!SnapshotMatches(baseline, baseline, 31903));
	auto replacement = baseline;
	replacement.vertexDescriptor = 0x200;
	assert(!SnapshotMatches(baseline, replacement, 31904));
	replacement = baseline;
	replacement.skinPartition = 4;
	assert(!SnapshotMatches(baseline, replacement, 31904));
	replacement = baseline;
	replacement.geometry = 5;
	assert(!SnapshotMatches(baseline, replacement, 31904));
	assert(UploadSizeMatches(31904, 31904));
	assert(!UploadSizeMatches(31904, 31900));
	assert(!UploadSizeMatches(31904, 32000));
	assert(!UploadSizeMatches(0, 0));

	using SKEE::BodyMorphDispatch::PreparedPartitionMatches;
	auto newer = baseline;
	newer.skinPartition = 6;
	auto next = newer;
	next.skinPartition = 7;
	assert(PreparedPartitionMatches(baseline, baseline, baseline, newer));
	assert(!PreparedPartitionMatches(baseline, newer, newer, next));
	assert(!PreparedPartitionMatches(newer, baseline, newer, next));
	assert(PreparedPartitionMatches(newer, newer, newer, next));

	using SKEE::BodyMorphDispatch::PreparedRequestMatches;
	using SKEE::BodyMorphDispatch::SnapshotRecord;
	// Requests are reserved before cloning the source. Both can capture the
	// same partition, but an older task cannot race the newer neutral reset.
	for (const bool olderRunsFirst : { false, true }) {
		SnapshotRecord attached{ baseline, 0 };
		const auto older = ++attached.latestRequest;
		const auto reset = ++attached.latestRequest;
		auto current = baseline;
		bool neutral = false;
		const auto run = [&](std::uint64_t request, const SnapshotBinding& prepared,
			const SnapshotBinding& candidate, bool neutralResult) {
			if (!PreparedRequestMatches(request, prepared, attached, current, candidate)) {
				return false;
			}
			current = candidate;
			attached.layout = candidate;
			neutral = neutralResult;
			return true;
		};
		if (olderRunsFirst) assert(!run(older, baseline, newer, false));
		assert(run(reset, baseline, next, true));
		if (!olderRunsFirst) assert(!run(older, baseline, newer, false));
		assert(neutral && current == next);

		// If another request starts after publication it captures the new source.
		const auto successive = ++attached.latestRequest;
		assert(run(successive, next, newer, false));
		assert(!neutral && current == newer);
		assert(!PreparedRequestMatches(successive, baseline, attached, current, next));
	}

	using SKEE::BodyMorphDispatch::StageThenPublish;
	const std::vector<std::size_t> sharedSlots{ 0, 1 };
	std::vector<int> liveBuffers{ 10, 20 };
	std::vector<int> replacements = liveBuffers;
	const auto stage = [&](std::size_t slot) { replacements[slot] += 1; };
	const auto publish = [&]() { liveBuffers = replacements; };
	assert(!StageThenPublish(sharedSlots, [&](std::size_t slot) {
		if (slot == 1) {
			return false;
		}
		stage(slot);
		return true;
	}, publish));
	assert(replacements[0] == 11);
	assert((liveBuffers == std::vector<int>{ 10, 20 }));
	replacements = liveBuffers;
	assert(StageThenPublish(sharedSlots, [&](std::size_t slot) {
		stage(slot);
		return true;
	}, publish));
	assert((liveBuffers == std::vector<int>{ 11, 21 }));

	TrackingMutex cacheMutex;
	bool dispatched = false;

	const auto result = SKEE::BodyMorphDispatch::PrepareThenDispatch(
		cacheMutex,
		[&]() {
			assert(cacheMutex.locked);
			return std::vector<int>{ 1, 2, 3 };
		},
		[&](std::vector<int> pending) {
			assert(!cacheMutex.locked);
			dispatched = true;
			return pending.size();
		});

	assert(dispatched);
	assert(result == 3);

	bool threw = false;
	try {
		SKEE::BodyMorphDispatch::PrepareThenDispatch(
			cacheMutex,
			[&]() -> std::vector<int> {
				assert(cacheMutex.locked);
				throw std::runtime_error("prepare failed");
			},
			[](std::vector<int>) {
				assert(false && "dispatch must not run after a prepare failure");
			});
	} catch (const std::runtime_error&) {
		threw = true;
	}

	assert(threw);
	assert(!cacheMutex.locked);
	return 0;
}
