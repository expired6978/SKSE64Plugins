#include "BodyMorphEventInterface.h"

#include <vector>

namespace
{
	template <class Callback>
	bool Register(std::mutex& lock, std::map<std::string, Callback>& callbacks, const char* key, Callback cb)
	{
		if (!key || !cb)
			return false;
		std::lock_guard locker(lock);
		return callbacks.emplace(key, cb).second;
	}

	template <class Callback>
	bool Unregister(std::mutex& lock, std::map<std::string, Callback>& callbacks, const char* key)
	{
		if (!key)
			return false;
		std::lock_guard locker(lock);
		return callbacks.erase(key) != 0;
	}

	// Copied so that callbacks run without the lock and may register or unregister
	template <class Callback>
	std::vector<Callback> Copy(std::mutex& lock, const std::map<std::string, Callback>& callbacks)
	{
		std::vector<Callback> result;
		std::lock_guard locker(lock);
		result.reserve(callbacks.size());
		for (auto& item : callbacks)
			result.push_back(item.second);
		return result;
	}
}

bool BodyMorphEventInterface::RegisterMorphChangeCallback(const char* key, MorphChangeCallback cb)
{
	return Register(m_lock, m_changeCallbacks, key, cb);
}

bool BodyMorphEventInterface::UnregisterMorphChangeCallback(const char* key)
{
	return Unregister(m_lock, m_changeCallbacks, key);
}

bool BodyMorphEventInterface::RegisterMorphUpdateCallback(const char* key, MorphUpdateCallback cb)
{
	return Register(m_lock, m_updateCallbacks, key, cb);
}

bool BodyMorphEventInterface::UnregisterMorphUpdateCallback(const char* key)
{
	return Unregister(m_lock, m_updateCallbacks, key);
}

void BodyMorphEventInterface::NotifyChange(RE::TESObjectREFR* refr, skee_u32 change, const char* morphName, const char* morphKey, float value)
{
	if (!refr)
		return;
	for (auto cb : Copy(m_lock, m_changeCallbacks))
		cb(refr, change, morphName, morphKey, value);
}

void BodyMorphEventInterface::NotifyUpdate(RE::TESObjectREFR* refr)
{
	if (!refr)
		return;
	for (auto cb : Copy(m_lock, m_updateCallbacks))
		cb(refr);
}
