#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <type_traits>
#include <utility>

namespace SKEE::BodyMorphDispatch
{
	// The engine can rename a standalone geometry during attachment. A sole TRI
	// shape is unambiguous in that case, but a multi-shape TRI needs a name match.
	template <class ShapeMap>
	auto FindDirectShape(const ShapeMap& shapes, const typename ShapeMap::key_type& geometryName)
	{
		auto match = shapes.find(geometryName);
		if (match == shapes.end() && shapes.size() == 1) {
			return shapes.begin();
		}
		return match;
	}

	struct SnapshotBinding
	{
		std::uintptr_t geometry{};
		std::uintptr_t skinInstance{};
		std::uintptr_t skinPartition{};
		std::uint64_t vertexDescriptor{};
		std::uint32_t vertexCount{};
		std::uint32_t partitionCount{};
		std::uint32_t vertexBytes{};
		std::uint32_t reserved{};

		bool operator==(const SnapshotBinding&) const = default;
	};

	struct SnapshotRecord
	{
		SnapshotBinding layout{};
		std::uint64_t latestRequest{};
	};

	inline bool SnapshotMatches(const SnapshotBinding& saved, const SnapshotBinding& current,
		std::uint32_t savedBytes)
	{
		return saved == current && current.vertexBytes != 0 && savedBytes == current.vertexBytes;
	}

	inline bool UploadSizeMatches(std::uint32_t vertexBytes, std::uint32_t bufferBytes)
	{
		// The upload and replacement paths consume a complete GPU resource.
		return vertexBytes != 0 && vertexBytes == bufferBytes;
	}

	inline bool PreparedPartitionMatches(const SnapshotBinding& prepared, const SnapshotBinding& attached,
		const SnapshotBinding& current, SnapshotBinding candidate)
	{
		candidate.skinPartition = prepared.skinPartition;
		return prepared == attached && prepared == current && prepared == candidate;
	}

	inline bool PreparedRequestMatches(std::uint64_t request, const SnapshotBinding& prepared,
		const SnapshotRecord& attached, const SnapshotBinding& current, const SnapshotBinding& candidate)
	{
		return request != 0 && request == attached.latestRequest &&
			PreparedPartitionMatches(prepared, attached.layout, current, candidate);
	}

	template <class Range, class Stage, class Publish>
	bool StageThenPublish(const Range& inputs, Stage stage, Publish publish)
	{
		for (const auto& input : inputs) {
			if (!stage(input)) {
				return false;
			}
		}
		publish();
		return true;
	}

	// Prepare work while the cache is protected, then release the cache lock
	// before handing that work to an external queue. Queue implementations may
	// execute tasks while holding their own lock, so dispatching while the cache
	// is locked creates a lock-order inversion when a queued task re-enters the
	// cache.
	template <class Mutex, class Prepare, class Dispatch>
	decltype(auto) PrepareThenDispatch(Mutex& a_mutex, Prepare&& a_prepare, Dispatch&& a_dispatch)
	{
		using pending_type = std::invoke_result_t<Prepare>;
		pending_type pending = [&]() {
			std::lock_guard lock(a_mutex);
			return std::invoke(std::forward<Prepare>(a_prepare));
		}();

		return std::invoke(std::forward<Dispatch>(a_dispatch), std::move(pending));
	}
}
