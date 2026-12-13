#pragma once

#include "IPluginInterface.h"

#include <map>
#include <mutex>
#include <string>

class BodyMorphEventInterface : public IBodyMorphEventInterface
{
public:
	virtual skee_u32 GetVersion() override { return kCurrentPluginVersion; }
	virtual void Revert() override { }

	virtual bool RegisterMorphChangeCallback(const char* key, MorphChangeCallback cb) override;
	virtual bool UnregisterMorphChangeCallback(const char* key) override;
	virtual bool RegisterMorphUpdateCallback(const char* key, MorphUpdateCallback cb) override;
	virtual bool UnregisterMorphUpdateCallback(const char* key) override;

	// Call without holding a lock the callbacks could need
	void NotifyChange(RE::TESObjectREFR* refr, skee_u32 change, const char* morphName, const char* morphKey, float value);
	void NotifyUpdate(RE::TESObjectREFR* refr);

private:
	std::mutex m_lock;
	std::map<std::string, MorphChangeCallback> m_changeCallbacks;
	std::map<std::string, MorphUpdateCallback> m_updateCallbacks;
};
