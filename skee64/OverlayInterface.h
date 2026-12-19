#pragma once

#include "IPluginInterface.h"
#include "SafeDataHolder.h"
#include <cstdint>
#include <RE/B/BGSHeadPart.h>
#include <RE/B/BSFaceGenNiNode.h>
#include <RE/B/BSShaderMaterial.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSTextureSet.h>
#include <RE/N/NiNode.h>
#include <RE/T/TESModelTextureSwap.h>
#include <RE/T/TESObjectARMA.h>
#include <RE/T/TESObjectARMO.h>
#include <RE/T/TESObjectREFR.h>

#include <condition_variable>
#include <thread>
#include <unordered_map>
#include <functional>
#include <vector>

#define FACE_NODE "Face [Ovl{}]"
#define FACE_NODE_SPELL "Face [SOvl{}]"
#define FACE_MESH "meshes\\actors\\character\\character assets\\face_overlay.nif"
#define FACE_MAGIC_MESH "meshes\\actors\\character\\character assets\\face_magicoverlay.nif"

#define HAIR_NODE "Hair [Ovl{}]"
#define HAIR_NODE_SPELL "Hair [SOvl{}]"
#define HAIR_MESH "meshes\\actors\\character\\character assets\\hair_overlay.nif"
#define HAIR_MAGIC_MESH "meshes\\actors\\character\\character assets\\hair_magicoverlay.nif"

#define BODY_NODE "Body [Ovl{}]"
#define BODY_NODE_SPELL "Body [SOvl{}]"
#define BODY_MESH "meshes\\actors\\character\\character assets\\body_overlay.nif"
#define BODY_MAGIC_MESH "meshes\\actors\\character\\character assets\\body_magicoverlay.nif"

#define HAND_NODE "Hands [Ovl{}]"
#define HAND_NODE_SPELL "Hands [SOvl{}]"
#define HAND_MESH "meshes\\actors\\character\\character assets\\hands_overlay.nif"
#define HAND_MAGIC_MESH "meshes\\actors\\character\\character assets\\hands_magicoverlay.nif"

#define FEET_NODE "Feet [Ovl{}]"
#define FEET_NODE_SPELL "Feet [SOvl{}]"
#define FEET_MESH "meshes\\actors\\character\\character assets\\feet_overlay.nif"
#define FEET_MAGIC_MESH "meshes\\actors\\character\\character assets\\feet_magicoverlay.nif"

enum class OverlayResetScope { CurrentMember, PreviousMember };

class SKSETaskRevertOverlay : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();

	SKSETaskRevertOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, std::uint32_t armorMask, std::uint32_t addonMask, bool resetDiffuse,
		OverlayResetScope scope = OverlayResetScope::CurrentMember);

	std::uint32_t			m_formId;
	RE::BSFixedString	m_nodeName;
	std::uint32_t			m_armorMask;
	std::uint32_t			m_addonMask;
	bool			m_resetDiffuse;
	OverlayResetScope	m_scope;
};

class SKSETaskRevertFaceOverlay : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();

	SKSETaskRevertFaceOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BGSHeadPart::HeadPartType partType, RE::BSShaderMaterial::Feature shaderType, bool resetDiffuse,
		OverlayResetScope scope = OverlayResetScope::CurrentMember);

	std::uint32_t			m_formId;
	RE::BSFixedString	m_nodeName;
	RE::BGSHeadPart::HeadPartType	m_partType;
	RE::BSShaderMaterial::Feature	m_shaderType;
	bool			m_resetDiffuse;
	OverlayResetScope	m_scope;
};

class SKSETaskInstallFaceOverlay : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();

	SKSETaskInstallFaceOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BSFixedString overlayPath, RE::BGSHeadPart::HeadPartType partType, RE::BSShaderMaterial::Feature shaderType);

	std::uint32_t			m_formId;
	RE::BSFixedString	m_nodeName;
	RE::BSFixedString	m_overlayPath;
	RE::BGSHeadPart::HeadPartType	m_partType;
	RE::BSShaderMaterial::Feature	m_shaderType;
};

class SKSETaskInstallOverlay : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();

	SKSETaskInstallOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BSFixedString overlayPath, std::uint32_t armorMask, std::uint32_t addonMask);

	std::uint32_t			m_formId;
	RE::BSFixedString	m_nodeName;
	RE::BSFixedString	m_overlayPath;
	std::uint32_t			m_armorMask;
	std::uint32_t			m_addonMask;
};

class SKSETaskModifyOverlay : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();
	virtual void Modify(RE::TESObjectREFR * reference, RE::NiAVObject * targetNode, RE::NiNode * parent) = 0;

	SKSETaskModifyOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName);

	std::uint32_t			m_formId;
	RE::BSFixedString	m_nodeName;
};

class SKSETaskUninstallOverlay : public SKSETaskModifyOverlay
{
public:
	virtual void Modify(RE::TESObjectREFR * reference, RE::NiAVObject * targetNode, RE::NiNode * parent);

	SKSETaskUninstallOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName) : SKSETaskModifyOverlay(refr, nodeName){};
};

class SKSETaskRevertOverlays : public SKSE::Impl::TaskDelegate
{
public:
	virtual void Run();
	void Run(RE::TESObjectREFR* reference);
	virtual void Dispose();

	SKSETaskRevertOverlays(RE::TESObjectREFR* refr, bool resetDiffuse, OverlayResetScope scope = OverlayResetScope::CurrentMember);

private:
	std::uint32_t	m_formId;
	bool	m_resetDiffuse;
	OverlayResetScope m_scope;
};

class OverlayHolder : public SafeDataHolder<std::unordered_map<RE::FormID, RE::ObjectRefHandle>>
{
public:
	void Save(SKSE::SerializationInterface * intfc, std::uint32_t kVersion);
	bool Load(SKSE::SerializationInterface * intfc, std::uint32_t kVersion);

	friend class OverlayInterface;
};

class OverlayCallbackHolder : public SafeDataHolder<std::map<std::string, IOverlayInterface::OverlayInstallCallback>>
{
public:
	friend class OverlayInterface;
};

class OverlayInterface
	: public IOverlayInterface
	, public IAddonAttachmentInterface
{
public:
	virtual skee_u32 GetVersion() override;

	void Save(SKSE::SerializationInterface * intfc, std::uint32_t kVersion);
	bool Load(SKSE::SerializationInterface * intfc, std::uint32_t kVersion);
	virtual void Revert() override;
	void BeginSaveLoad();
	void FinishSaveLoad(bool loaded);

	virtual bool HasOverlays(RE::TESObjectREFR * reference) override;
	virtual void AddOverlays(RE::TESObjectREFR * reference, bool immediate = false) override;
	virtual void RemoveOverlays(RE::TESObjectREFR * reference, bool immediate = false) override;
	virtual void RevertOverlays(RE::TESObjectREFR * reference, bool resetDiffuse, bool immediate = false) override;
	virtual void RevertOverlay(RE::TESObjectREFR * reference, const char* nodeName, skee_u32 armorMask, skee_u32 addonMask, bool resetDiffuse, bool immediate = false) override;
	virtual void EraseOverlays(RE::TESObjectREFR * reference, bool immediate = false) override;
	virtual void RevertHeadOverlays(RE::TESObjectREFR * reference, bool resetDiffuse, bool immediate = false) override;
	virtual void RevertHeadOverlay(RE::TESObjectREFR * reference, const char* nodeName, skee_u32 partType, skee_u32 shaderType, bool resetDiffuse, bool immediate = false) override;
	virtual skee_u32 GetOverlayCount(OverlayType type, OverlayLocation location) override;
	virtual const char* GetOverlayFormat(OverlayType type, OverlayLocation location) override;

	virtual bool RegisterInstallCallback(const char* key, OverlayInstallCallback cb) override;
	virtual bool UnregisterInstallCallback(const char* key) override;

	virtual void SetupOverlay(std::uint32_t primaryCount, const char * primaryPath, const char * primaryNode, std::uint32_t secondaryCount, const char * secondaryPath, const char * secondaryNode, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode);

	virtual void UninstallOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::NiNode * parent);
	virtual void InstallOverlay(const char * nodeName, const char * path, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * destination, RE::BGSTextureSet * textureSet = NULL);
	virtual void ResetOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * destination, RE::BGSTextureSet * textureSet = NULL, bool resetDiffuse = false); // Re-applies the skin's textures

	virtual std::string & GetDefaultTexture();
	virtual void SetDefaultTexture(const std::string & newTexture);

	// Relinks an overlay node by name to the new source
	virtual void RelinkOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * skeleton);

	// Relinks structured name of overlays to new source
	virtual void RelinkOverlays(std::uint32_t primaryCount, const char * primaryNode, std::uint32_t secondaryCount, const char * secondaryNode, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode);

	// Builds default overlays
	virtual void BuildOverlays(std::uint32_t armorMask, std::uint32_t addonMask, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode);

	// Relinks default overlays
	virtual void RebuildOverlays(std::uint32_t armorMask, std::uint32_t addonMask, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode);

	void QueueOverlayBuild(RE::TESObjectREFR* reference, bool immediate = false);

	void Visit(std::function<void(std::uint32_t)> visitor);
	void PrintDiagnostics();

private:
	friend class SKSETaskReconcileOverlays;

	enum class OverlayRequest { Add, Remove, Refresh };
	enum class OverlayAction { Build, Detach, Reset };
	enum class OverlayResume { None, Inline, Queue };
	using OverlayHandleId = RE::ObjectRefHandle::native_handle_type;

	struct OverlayWork {
		std::uint64_t ticket = 0;
		RE::FormID formId = 0;
		OverlayAction action = OverlayAction::Build;
		OverlayResume resume = OverlayResume::None;
		std::thread::id runner;
		RE::ObjectRefHandle target;
	};

	void RequestOverlayWork(RE::TESObjectREFR* reference, OverlayRequest request, bool immediate);
	void RunOverlayWork(OverlayHandleId targetId, std::uint64_t ticket, bool immediate);
	void UpdateOverlayNodes(RE::TESObjectREFR* reference);
	void DetachOverlayNodes(RE::TESObjectREFR* reference);
	bool BindOverlayActorOnAttach(RE::TESObjectREFR* reference);

	std::string defaultTexture;
	OverlayHolder overlays;
	OverlayCallbackHolder m_callbacks;
	// Protected by overlays.m_lock. Keep entries only while scene work is outstanding.
	std::unordered_map<OverlayHandleId, OverlayWork> m_overlayWork;
	std::uint64_t m_overlayWorkTicket = 0;
	std::condition_variable_any m_overlayWorkChanged;
	std::vector<std::pair<RE::FormID, RE::ObjectRefHandle>> m_membersBeforeSaveLoad;

	// Inherited via IAddonAttachmentInterface
	virtual void OnAttach(RE::TESObjectREFR * refr, RE::TESObjectARMO * armor, RE::TESObjectARMA * addon, RE::NiAVObject * object, bool isFirstPerson, RE::NiNode * skeleton, RE::NiNode * root) override;
};
