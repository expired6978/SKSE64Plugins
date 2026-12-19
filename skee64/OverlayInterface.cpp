#include "SKEETasks.h"


#include "RE/N/NiGeometry.h"
#include "RE/N/NiRTTI.h"
#include "RE/N/NiExtraData.h"

#include "ActorUpdateManager.h"
#include "OverlayInterface.h"
#include "OverrideInterface.h"
#include "BodyMorphInterface.h"
#include "OverrideVariant.h"
#include "ShaderUtilities.h"
#include "NifUtils.h"
#include "SKEEHooks.h"
#include "Utilities.h"

// windows.h maps the Win32 API name to an intrinsic, which would hide the
// REX::W32 declaration below.
#ifdef InterlockedIncrement
#undef InterlockedIncrement
#endif

#include <unordered_set>
#include <exception>
#include <format>
#include <vector>
#include <cstdint>
#include "NiRTTIUtils.h"

extern ActorUpdateManager				g_actorUpdateManager;
extern OverlayInterface					g_overlayInterface;
extern OverrideInterface				g_overrideInterface;
extern BodyMorphInterface				g_bodyMorphInterface;

extern const SKSE::TaskInterface* g_task;

extern bool		g_enableFaceOverlays;
extern bool		g_enableOverlays;
extern bool		g_playerOnly;

extern std::uint32_t	g_numBodyOverlays;
extern std::uint32_t	g_numHandOverlays;
extern std::uint32_t	g_numFeetOverlays;
extern std::uint32_t	g_numFaceOverlays;
extern std::uint32_t	g_numSpellBodyOverlays;
extern std::uint32_t	g_numSpellHandOverlays;
extern std::uint32_t	g_numSpellFeetOverlays;
extern std::uint32_t	g_numSpellFaceOverlays;

extern bool		g_overlayAlphaOverride;
extern std::uint16_t	g_overlayAlphaFlags;
extern std::uint16_t	g_overlayAlphaThreshold;
extern bool		g_overlayForceDecal;

extern bool		g_immediateArmor;

extern std::unordered_set<void*> g_adjustedBlocks;

namespace
{
	thread_local unsigned overlayInstallCallbackDepth = 0;

	struct OverlayInstallCallbackScope {
		OverlayInstallCallbackScope() { ++overlayInstallCallbackDepth; }
		~OverlayInstallCallbackScope() { --overlayInstallCallbackDepth; }
	};
}

skee_u32 OverlayInterface::GetVersion()
{
	return kCurrentPluginVersion;
}

void OverlayInterface::UninstallOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::NiNode * parent)
{
	if(!parent)
		return;

	// Remove all overlay instances
	RE::BSFixedString overlayName(nodeName);
	RE::NiAVObject* foundObject = parent->GetObjectByName(overlayName);
	while(foundObject)
	{
		RE::BSGeometry* foundGeometry = foundObject ? foundObject->AsGeometry() : nullptr;
		if(foundGeometry)
		{
			foundGeometry->GetGeometryRuntimeData().skinInstance = nullptr;
		}

		if (foundObject->parent)
			foundObject->parent->DetachChild(foundObject);
		
		foundObject = parent->GetObjectByName(overlayName);
	}
}

void OverlayInterface::InstallOverlay(const char * nodeName, const char * path, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * destination, RE::BGSTextureSet * textureSet)
{
	RE::NiPointer<RE::NiAVObject> newShape;
	RE::NiPointer<RE::NiProperty> alphaProperty;
	RE::NiPointer<RE::NiProperty> shaderProperty;
	RE::BSFixedString overlayName(nodeName);
	RE::NiAVObject * foundGeometry = destination->GetObjectByName(overlayName);
	if (foundGeometry)
	{
		auto* castObj = foundGeometry ? foundGeometry->AsGeometry() : nullptr;
		newShape.reset(castObj);
	}

	bool attachNew = false;
	if(!newShape)
	{
		RE::BSResourceNiBinaryStream binaryStream(path);
		if(!binaryStream.good()) {
			return;
		}

		// Load the overlay NIF and locate its first geometry. The loaded geometry's
		// shader/alpha properties are carried onto the new shape; attachNew marks that a
		// fresh overlay should be attached to the destination node.
		NifStreamWrapper niStream;
		if (!niStream->Load1(&binaryStream)) {
			return;
		}

		for (std::uint32_t t = 0; t < niStream->topObjects.size() && !attachNew; ++t)
		{
			RE::NiObject* root = niStream->topObjects[t].get();
			if (!root)
				continue;

			auto captureGeometry = [&](RE::NiGeometry* geometry) {
				shaderProperty = geometry->spEffectState;
				alphaProperty = geometry->spPropertyState;
				attachNew = true;
			};

			if (RE::NiNode* node = root ? root->AsNode() : nullptr) {
				VisitObjects(node, [&](RE::NiAVObject* object) -> bool {
					if (auto * geometry = object ? object->AsNiGeometry() : nullptr) {
						captureGeometry(geometry);
						return true;
					}
					return false;
				});
			} else if (auto * geometry = root ? root->AsNiGeometry() : nullptr) {
				captureGeometry(geometry);
			}
		}

		// Create a fresh empty shape matching source's type, then copy fields from source
		// (legacy InstallOverlay). Not a deep copy — the overlay carries source's structure
		// (vertices/skin/dynamic data) but the NIF's shader/alpha properties.
		RE::NiAVObject* newShapeRaw = nullptr;
		if (source->AsDynamicTriShape()) {
			newShapeRaw = SKEE::CreateBSDynamicTriShape();
		} else {
			newShapeRaw = SKEE::CreateBSTriShape();
		}
		if (newShapeRaw) {
			newShape.reset(newShapeRaw);
			newShape->name = overlayName;
			newShape->flags.set(RE::NiAVObject::Flag::kAlwaysDraw);
		}
	}
	

	auto * targetShape = newShape.get() ? newShape.get()->AsGeometry() : nullptr;
	if(targetShape)
	{
		targetShape->vertexDesc = source->vertexDesc;

		if (shaderProperty && shaderProperty.get())
			targetShape->GetGeometryRuntimeData().shaderProperty.reset(static_cast<RE::BSShaderProperty*>(shaderProperty.get()));
		if (alphaProperty && alphaProperty.get())
			targetShape->GetGeometryRuntimeData().alphaProperty.reset(static_cast<RE::NiAlphaProperty*>(alphaProperty.get()));

		// Dynamic shape data copy: share the buffer when in g_adjustedBlocks, else memcpy.
		if (auto * newDynShape = targetShape ? targetShape->AsDynamicTriShape() : nullptr) {
			if (auto * sourceShape = source ? source->AsDynamicTriShape() : nullptr) {
				auto & srcRT = sourceShape->GetDynamicTrishapeRuntimeData();
				auto & dstRT = newDynShape->GetDynamicTrishapeRuntimeData();
				dstRT.dataSize = srcRT.dataSize;
				dstRT.frameCount = srcRT.frameCount;
				if (g_enableFaceOverlays && g_adjustedBlocks.find(srcRT.dynamicData) != g_adjustedBlocks.end()) {
					void * ptr = reinterpret_cast<void*>((uintptr_t)srcRT.dynamicData - 0x10);
					REX::W32::InterlockedIncrement(reinterpret_cast<volatile std::uint32_t*>(ptr));
					dstRT.dynamicData = srcRT.dynamicData;  // shared buffer
				} else {
					dstRT.dynamicData = RE::NiMalloc(srcRT.dataSize);
					if (dstRT.dynamicData) {
						std::memcpy(dstRT.dynamicData, srcRT.dynamicData, srcRT.dataSize);
					}
				}
				dstRT.unk178 = srcRT.unk178;
				dstRT.unk17C = 0;
			}
		}

		targetShape->local = source->local;  // m_localTransform
		targetShape->GetGeometryRuntimeData().skinInstance = source->GetGeometryRuntimeData().skinInstance;

		RE::NiProperty * newProperty = netimmerse_cast<RE::NiProperty*>(targetShape->GetGeometryRuntimeData().shaderProperty.get());
		RE::NiProperty * sourceProperty = netimmerse_cast<RE::NiProperty*>(source->GetGeometryRuntimeData().shaderProperty.get());

		auto * shaderProperty = netimmerse_cast<RE::BSLightingShaderProperty*>(newProperty);
		auto * sourceShader = netimmerse_cast<RE::BSLightingShaderProperty*>(sourceProperty);
		if(sourceShader && shaderProperty) {
			if (sourceShader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kVertexAlpha))
				shaderProperty->flags.set(RE::BSShaderProperty::EShaderPropertyFlag::kVertexAlpha);
			else
				shaderProperty->flags.reset(RE::BSShaderProperty::EShaderPropertyFlag::kVertexAlpha);

			if (sourceShader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals))
				shaderProperty->flags.set(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);
			else
				shaderProperty->flags.reset(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);

			if (g_overlayForceDecal && !shaderProperty->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kDecal)) {
				shaderProperty->flags.set(RE::BSShaderProperty::EShaderPropertyFlag::kDecal);
			}

			if (netimmerse_isKind<RE::BSLightingShaderProperty>(sourceShader) && netimmerse_isKind<RE::BSLightingShaderProperty>(shaderProperty))
			{
				RE::BSLightingShaderMaterial * sourceMaterial = (RE::BSLightingShaderMaterial *)sourceShader->material;
				RE::BSLightingShaderMaterial * targetMaterial = (RE::BSLightingShaderMaterial *)shaderProperty->material;

				if(sourceMaterial && targetMaterial)
				{
					// Copy the remaining textures
					if(!textureSet)
					{
						for(std::uint32_t i = 1; i < RE::BSTextureSet::Texture::kTotal; i++)
						{
							const char * texturePath = (sourceMaterial->textureSet ? sourceMaterial->textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i)) : "");
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), texturePath); };
						}
					}
					else
					{
						for (std::uint32_t i = 1; i < RE::BSTextureSet::Texture::kTotal; i++)
						{
							const char* texturePath = textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i));
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), texturePath); };
						}
					}
					
					targetMaterial->ClearTextures();
					SKEE::InvalidateTextures(shaderProperty, 0);
					SKEE::InitializeShader(shaderProperty, targetShape);
				}
			}
		}

		if(g_overlayAlphaOverride) {
			auto* alphaProp = targetShape->GetGeometryRuntimeData().alphaProperty.get();
			if(alphaProp) {
				alphaProp->alphaFlags = g_overlayAlphaFlags;
				alphaProp->alphaThreshold = g_overlayAlphaThreshold;
			}
		}

		g_overrideInterface.Impl_ApplyNodeOverrides(refr, newShape.get(), true);

		{
			std::lock_guard locker(m_callbacks.m_lock);
			OverlayInstallCallbackScope callbackScope;
			for (auto cb : m_callbacks.m_data) {
				cb.second(refr, newShape.get());
			}
		}

		if(attachNew) {
			destination->AttachChild(newShape.get(), false);
#ifdef _DEBUG
			SKSE::log::debug("{} - Successfully installed overlay {} to actor: {:08X}", __FUNCTION__, newShape->name, refr->formID);
#endif
		}
	}
}

void OverlayInterface::ResetOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * destination, RE::BGSTextureSet * textureSet, bool resetDiffuse)
{
	RE::NiNode* rootNode = nullptr;
	RE::BSGeometry* foundGeometry = nullptr;

	RE::BSFixedString overlayName(nodeName);
	RE::NiAVObject* foundNode = destination->GetObjectByName(overlayName);
	if(foundNode)
		foundGeometry = foundNode ? foundNode->AsGeometry() : nullptr;

	if(foundGeometry)
	{
		RE::BSLightingShaderProperty* shaderProperty = netimmerse_cast<RE::BSLightingShaderProperty*>(foundGeometry->GetGeometryRuntimeData().shaderProperty.get());
		RE::BSLightingShaderProperty* sourceShader = netimmerse_cast<RE::BSLightingShaderProperty*>(source->GetGeometryRuntimeData().shaderProperty.get());
		if(sourceShader && shaderProperty)
		{
			if(netimmerse_isKind<RE::BSLightingShaderProperty>(sourceShader) && netimmerse_isKind<RE::BSLightingShaderProperty>(shaderProperty))
			{
				RE::BSLightingShaderMaterial* sourceMaterial = (RE::BSLightingShaderMaterial *)sourceShader->material;
				RE::BSLightingShaderMaterial* targetMaterial = (RE::BSLightingShaderMaterial *)shaderProperty->material;

				if(sourceMaterial && targetMaterial)
				{
					/*NiColor color;
					color.r = 0;
					color.g = 0;
					color.b = 0;
					OverrideVariant defaultValue;
					defaultValue.SetColor(OverrideVariant::kParam_ShaderEmissiveColor, -1, color);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderEmissiveMultiple, -1, 1.0);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderAlpha, -1, 1.0);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderGlossiness, -1, 30.0);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderSpecularStrength, -1, 3.0);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderLightingEffect1, -1, 0.4);
					SetShaderProperty(foundGeometry, &defaultValue, true);
					defaultValue.SetFloat(OverrideVariant::kParam_ShaderLightingEffect2, -1, 2.0);
					SetShaderProperty(foundGeometry, &defaultValue, true);*/

					// Copy the remaining textures
					if(!textureSet)
					{
						if (resetDiffuse)
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(RE::BSTextureSet::Texture(0), GetDefaultTexture().c_str()); }

						for(std::uint32_t i = 1; i < RE::BSTextureSet::Texture::kTotal; i++)
						{
							const char * texturePath = (sourceMaterial->textureSet ? sourceMaterial->textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i)) : "");
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), texturePath); };
						}
					}
					else
					{
						if (resetDiffuse)
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(RE::BSTextureSet::Texture(0), GetDefaultTexture().c_str()); }

						for(std::uint32_t i = 1; i < RE::BSTextureSet::Texture::kTotal; i++)
							if (targetMaterial->textureSet) { targetMaterial->textureSet->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i))); }
					}
					targetMaterial->ClearTextures();
					SKEE::InvalidateTextures(shaderProperty, 0);
					SKEE::InitializeShader(shaderProperty, static_cast<RE::BSGeometry*>(foundGeometry));
				}
			}
		}
	}
}

void OverlayInterface::RelinkOverlay(const char * nodeName, RE::TESObjectREFR * refr, RE::BSGeometry * source, RE::NiNode * skeleton)
{
	RE::NiNode* rootNode = nullptr;
	RE::BSGeometry* foundGeometry = nullptr;
	RE::BSFixedString overlayName(nodeName);
	RE::NiAVObject* foundNode = skeleton->GetObjectByName(overlayName);
	if (foundNode)
		foundGeometry = foundNode ? foundNode->AsGeometry() : nullptr;

	if (source && foundGeometry)
	{
		foundGeometry->vertexDesc = source->vertexDesc;
		auto sourceSkin = source->GetGeometryRuntimeData().skinInstance;
		if (sourceSkin) {
			auto* clonedSkin = DetachedCopy(sourceSkin.get());
			foundGeometry->GetGeometryRuntimeData().skinInstance.reset(clonedSkin);
		}
	}
}

RE::TESObjectARMA* GetArmorAddonByMask(RE::TESRace * race, RE::TESObjectARMO * armor, std::uint32_t mask)
{
	RE::TESObjectARMA* currentAddon = nullptr;
	for(std::uint32_t i = 0; i < armor->armorAddons.size(); i++)
	{
		currentAddon = armor->armorAddons[i];
		if(currentAddon->IsValidRace(race) && (currentAddon->GetSlotMask().underlying() & mask) == mask) {
			return currentAddon;
		}
	}

	return nullptr;
}

SKSETaskRevertOverlay::SKSETaskRevertOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, std::uint32_t armorMask, std::uint32_t addonMask, bool resetDiffuse, OverlayResetScope scope)
{
	m_formId = refr->formID;
	m_nodeName = nodeName;
	m_armorMask = armorMask;
	m_addonMask = addonMask;
	m_resetDiffuse = resetDiffuse;
	m_scope = scope;
}

void SKSETaskRevertOverlay::Run()
{
	RE::TESForm * form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskRevertOverlay::Run(RE::TESObjectREFR* reference)
{
	if (reference && (m_scope == OverlayResetScope::PreviousMember || g_overlayInterface.HasOverlays(reference)))
	{
		RE::Actor * actor = reference ? reference->As<RE::Actor>() : nullptr;
		if(actor)
		{
			RE::TESForm * form = GetSkinForm(actor, m_armorMask);
			if(RE::TESObjectARMO * armor = form ? form->As<RE::TESObjectARMO>() : nullptr)
			{
				RE::TESObjectARMA* foundAddon = GetArmorAddonByMask(actor->race, armor, m_addonMask);
				if(foundAddon)
				{
					VisitArmorAddon(actor, armor, foundAddon, [&](bool isFP, RE::NiNode * rootNode, RE::NiAVObject * armorNode)
					{
						RE::BSGeometry * firstSkin = GetFirstShaderType(armorNode, static_cast<std::uint32_t>(RE::BSShaderMaterial::Feature::kFaceGenRGBTint));
						if (firstSkin)
						{
							g_overlayInterface.ResetOverlay(m_nodeName.c_str(), actor, firstSkin, rootNode, NULL, m_resetDiffuse);
						}
					});
				}
			}
		}
	}
}

void SKSETaskRevertOverlay::Dispose()
{
	delete this;
}

SKSETaskRevertFaceOverlay::SKSETaskRevertFaceOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BGSHeadPart::HeadPartType partType, RE::BSShaderMaterial::Feature shaderType, bool resetDiffuse, OverlayResetScope scope)
{
	m_formId = refr->formID;
	m_nodeName = nodeName;
	m_partType = partType;
	m_shaderType = shaderType;
	m_resetDiffuse = resetDiffuse;
	m_scope = scope;
}

void SKSETaskRevertFaceOverlay::Run()
{
	RE::TESForm * form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskRevertFaceOverlay::Run(RE::TESObjectREFR* reference)
{
	if (reference && (m_scope == OverlayResetScope::PreviousMember || g_overlayInterface.HasOverlays(reference)))
	{
		RE::Actor * actor = reference ? reference->As<RE::Actor>() : nullptr;
		if(actor)
		{
			RE::BSFaceGenNiNode* faceNode = GetFaceGenNiNode(static_cast<RE::Actor*>(reference));
			RE::TESNPC* actorBase = reference->GetBaseObject() ? reference->GetBaseObject()->As<RE::TESNPC>() : nullptr;
			if (!actorBase)
				return;
			RE::BGSHeadPart* headPart = actorBase->GetCurrentHeadPartByType(m_partType);
			RE::BSFixedString rootName("NPC Root [Root]");
			RE::NiNode* skeletonRoot = actor->Get3D(false) ? actor->Get3D(false)->AsNode() : nullptr;
			RE::BGSTextureSet* textureSet = nullptr;
			if(actorBase->headRelatedData)
				textureSet = actorBase->headRelatedData->faceDetails;

			if(skeletonRoot && faceNode && headPart)
			{
				RE::NiAVObject* root = skeletonRoot->GetObjectByName(rootName);
				if(root)
				{
					RE::NiNode* rootNode = root ? root->AsNode() : nullptr;
					if(rootNode)
					{
						RE::NiAVObject* headNode = faceNode->GetObjectByName(headPart->formEditorID.c_str());
						if(headNode)
						{
							RE::BSGeometry* firstFace = GetFirstShaderType(headNode, static_cast<std::uint32_t>(m_shaderType));
							if(firstFace)
							{
								g_overlayInterface.ResetOverlay(m_nodeName.c_str(), actor, firstFace, rootNode, textureSet, m_resetDiffuse);
							}
						}
					}
				}
			}
		}
	}
}

void SKSETaskRevertFaceOverlay::Dispose()
{
	delete this;
}

SKSETaskInstallOverlay::SKSETaskInstallOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BSFixedString overlayPath, std::uint32_t armorMask, std::uint32_t addonMask)
{
	m_formId = refr->formID;
	m_nodeName = nodeName;
	m_overlayPath = overlayPath;
	m_armorMask = armorMask;
	m_addonMask = addonMask;
}

void SKSETaskInstallOverlay::Run()
{
	RE::TESForm* form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskInstallOverlay::Run(RE::TESObjectREFR* reference)
{
	if (reference && g_overlayInterface.HasOverlays(reference))
	{
		RE::Actor* actor = reference ? reference->As<RE::Actor>() : nullptr;
		if(actor)
		{
#ifdef _DEBUG
			SKSE::log::debug("{} - Installing Overlay {} from {} to actor: {:08X}", __FUNCTION__, m_nodeName.c_str(), m_overlayPath.c_str(), actor->formID);
#endif
			RE::TESForm* form = GetSkinForm(actor, m_armorMask);
			if(RE::TESObjectARMO* armor = form ? form->As<RE::TESObjectARMO>() : nullptr)
			{
#ifdef _DEBUG
				SKSE::log::debug("{} - Installing Overlay to Armor: {:08X} on RE::Actor: {:08X}", __FUNCTION__, armor->formID, actor->formID);
#endif
				RE::TESObjectARMA* foundAddon = GetArmorAddonByMask(actor->race, armor, m_addonMask);
				if(foundAddon)
				{
					VisitArmorAddon(actor, armor, foundAddon, [&](bool isFirstPerson, RE::NiNode* skeleton, RE::NiAVObject* armorNode)
					{
						RE::BSGeometry* firstSkin = GetFirstShaderType(armorNode, static_cast<std::uint32_t>(RE::BSShaderMaterial::Feature::kFaceGenRGBTint));
						if (firstSkin)
						{
							RE::BSFixedString rootName("NPC Root [Root]");
							RE::NiAVObject* root = skeleton->GetObjectByName(rootName);
							if (RE::NiNode* rootNode = root ? root->AsNode() : nullptr) {
#ifdef _DEBUG
								SKSE::log::debug("{} - Installing Overlay {} to {:08X} on skeleton [{:#x}]", __FUNCTION__, m_nodeName.c_str(), actor->formID, (std::uintptr_t)skeleton);
#endif
								g_overlayInterface.InstallOverlay(m_nodeName.c_str(), m_overlayPath.c_str(), actor, firstSkin, rootNode);
							}
						}
					});
				}
#ifdef _DEBUG
				else {
					SKSE::log::debug("{} - Failed to locate addon by mask {} for Armor: {:08X} on RE::Actor: {:08X}", __FUNCTION__, m_addonMask, armor->formID, actor->formID);
				}
#endif
			}
		}
	}
}

void SKSETaskInstallOverlay::Dispose()
{
	delete this;
}

SKSETaskInstallFaceOverlay::SKSETaskInstallFaceOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName, RE::BSFixedString overlayPath, RE::BGSHeadPart::HeadPartType partType, RE::BSShaderMaterial::Feature shaderType)
{
	m_formId = refr->formID;
	m_nodeName = nodeName;
	m_overlayPath = overlayPath;
	m_partType = partType;
	m_shaderType = shaderType;
}

void SKSETaskInstallFaceOverlay::Run()
{
	RE::TESForm* form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskInstallFaceOverlay::Run(RE::TESObjectREFR* reference)
{
	if (reference && g_overlayInterface.HasOverlays(reference))
	{
		RE::Actor* actor = reference ? reference->As<RE::Actor>() : nullptr;
		if(actor)
		{
			RE::BSFaceGenNiNode* faceNode = GetFaceGenNiNode(static_cast<RE::Actor*>(reference));
			RE::TESNPC* actorBase = reference->GetBaseObject() ? reference->GetBaseObject()->As<RE::TESNPC>() : nullptr;
			RE::BGSHeadPart* headPart = actorBase->GetCurrentHeadPartByType(m_partType);
			RE::BSFixedString rootName("NPC Root [Root]");
			RE::NiNode* skeletonRoot = actor->Get3D(false) ? actor->Get3D(false)->AsNode() : nullptr;
			RE::BGSTextureSet* textureSet = nullptr;
			if(actorBase->headRelatedData)
				textureSet = actorBase->headRelatedData->faceDetails;

#ifdef _DEBUG
			SKSE::log::debug("{} - Installing Face Overlay {} from {} to actor: {:08X} - Face [{:#x}] Skeleton [{:#x}] HeadPart [{:#x}]", __FUNCTION__, m_nodeName.c_str(), m_overlayPath.c_str(), actor->formID, (std::uintptr_t)faceNode, (std::uintptr_t)skeletonRoot, (std::uintptr_t)headPart);
#endif
			if(skeletonRoot && faceNode && headPart)
			{
				RE::NiAVObject* root = skeletonRoot->GetObjectByName(rootName);
				if(root)
				{
					RE::NiNode* rootNode = root ? root->AsNode() : nullptr;
					if(rootNode)
					{
						// Already installed, update its visibility
						if(RE::NiAVObject* foundOverlay = root->GetObjectByName(m_nodeName))
						{
							bool hiddenFlag = (faceNode->flags & 0x01) == 0x01;
							if(hiddenFlag)
								foundOverlay->flags.set(RE::NiAVObject::Flag::kHidden);
							else
								foundOverlay->flags.reset(RE::NiAVObject::Flag::kHidden);
#ifdef _DEBUG
							SKSE::log::info("{} - Toggling Face Overlay {} to {:08X} on skeleton", __FUNCTION__, m_nodeName.c_str(), actor->formID);
#endif
							return;
						}

						RE::NiAVObject* headNode = faceNode->GetObjectByName(headPart->formEditorID.c_str());
						if(headNode)
						{
							RE::BSGeometry* firstFace = GetFirstShaderType(headNode, static_cast<std::uint32_t>(m_shaderType));
							if(firstFace)
							{
#ifdef _DEBUG
								SKSE::log::info("{} - Installing Face Overlay {} to {:08X} on skeleton", __FUNCTION__, m_nodeName.c_str(), actor->formID);
#endif
								g_overlayInterface.InstallOverlay(m_nodeName.c_str(), m_overlayPath.c_str(), actor, firstFace, rootNode, textureSet);
							}
						}
					}
				}
			}
		}
	}
}

void SKSETaskInstallFaceOverlay::Dispose()
{
	delete this;
}

SKSETaskModifyOverlay::SKSETaskModifyOverlay(RE::TESObjectREFR * refr, RE::BSFixedString nodeName)
{
	m_formId = refr->formID;
	m_nodeName = nodeName;
}

void SKSETaskModifyOverlay::Run()
{
	RE::TESForm* form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskModifyOverlay::Run(RE::TESObjectREFR* reference)
{
	if (reference && g_overlayInterface.HasOverlays(reference))
	{
		RE::Actor* actor = reference ? reference->As<RE::Actor>() : nullptr;
		if (actor)
		{
			VisitSkeletalRoots(actor, [&](RE::NiNode* rootNode, bool isFirstPerson)
			{
				RE::NiAVObject* overlayNode = rootNode->GetObjectByName(m_nodeName);
				if (overlayNode)
				{
#ifdef _DEBUG
					SKSE::log::info("{} - Modifying Overlay {} from {:08X} on skeleton", __FUNCTION__, m_nodeName.c_str(), actor->formID);
#endif
					Modify(actor, overlayNode, rootNode);
				}
			});
		}
	}
}

void SKSETaskModifyOverlay::Dispose()
{
	delete this;
}

void SKSETaskUninstallOverlay::Modify(RE::TESObjectREFR * reference, RE::NiAVObject * targetNode, RE::NiNode * parent)
{
	g_overlayInterface.UninstallOverlay(targetNode->name.c_str(), reference, parent);
}

void OverlayInterface::SetupOverlay(std::uint32_t primaryCount, const char * primaryPath, const char * primaryNode, std::uint32_t secondaryCount, const char * secondaryPath, const char * secondaryNode, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode)
{
	RE::BSGeometry * skin = GetFirstShaderType(resultNode, static_cast<std::uint32_t>(RE::BSShaderMaterial::Feature::kFaceGenRGBTint));
	if(skin)
	{
#ifdef _DEBUG
		SKSE::log::info("{} - Installing body overlay for {} on {:08X}", __FUNCTION__, skin->name, refr->formID);
#endif
		for(std::uint32_t i = 0; i < primaryCount; i++)
		{
			auto nodeName = std::vformat(primaryNode, std::make_format_args(i));
			InstallOverlay(nodeName.c_str(), primaryPath, refr, skin, boneTree);
		}
		for(std::uint32_t i = 0; i < secondaryCount; i++)
		{
			auto nodeName = std::vformat(secondaryNode, std::make_format_args(i));
			InstallOverlay(nodeName.c_str(), secondaryPath, refr, skin, boneTree);
		}
	}
	else
	{
#ifdef _DEBUG
		SKSE::log::info("{} - Uninstalling body overlay on {:08X}", __FUNCTION__, refr->formID);
#endif
		for(std::uint32_t i = 0; i < primaryCount; i++)
		{
			auto nodeName = std::vformat(primaryNode, std::make_format_args(i));
			UninstallOverlay(nodeName.c_str(), refr, boneTree);
		}

		for(std::uint32_t i = 0; i < secondaryCount; i++)
		{
			auto nodeName = std::vformat(secondaryNode, std::make_format_args(i));
			UninstallOverlay(nodeName.c_str(), refr, boneTree);
		}
	}
}

void OverlayInterface::RelinkOverlays(std::uint32_t primaryCount, const char * primaryNode, std::uint32_t secondaryCount, const char * secondaryNode, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode)
{
	RE::BSGeometry* skin = GetFirstShaderType(resultNode, static_cast<std::uint32_t>(RE::BSShaderMaterial::Feature::kFaceGenRGBTint));
	if (skin)
	{
		for (std::uint32_t i = 0; i < primaryCount; i++)
		{
			auto nodeName = std::vformat(primaryNode, std::make_format_args(i));
			RelinkOverlay(nodeName.c_str(), refr, skin, boneTree);
		}
		for (std::uint32_t i = 0; i < secondaryCount; i++)
		{
			auto nodeName = std::vformat(secondaryNode, std::make_format_args(i));
			RelinkOverlay(nodeName.c_str(), refr, skin, boneTree);
		}
	}
}

void OverlayInterface::BuildOverlays(std::uint32_t armorMask, std::uint32_t addonMask, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode)
{
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody)
	{
		SetupOverlay(g_numBodyOverlays, BODY_MESH, BODY_NODE, g_numSpellBodyOverlays, BODY_MAGIC_MESH, BODY_NODE_SPELL, refr, boneTree, resultNode);
	}
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands)
	{
		SetupOverlay(g_numHandOverlays, HAND_MESH, HAND_NODE, g_numSpellHandOverlays, HAND_MAGIC_MESH, HAND_NODE_SPELL, refr, boneTree, resultNode);
	}
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet)
	{
		SetupOverlay(g_numFeetOverlays, FEET_MESH, FEET_NODE, g_numSpellFeetOverlays, FEET_MAGIC_MESH, FEET_NODE_SPELL, refr, boneTree, resultNode);
	}
}

void OverlayInterface::RebuildOverlays(std::uint32_t armorMask, std::uint32_t addonMask, RE::TESObjectREFR * refr, RE::NiNode * boneTree, RE::NiAVObject * resultNode)
{
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody)
	{
		RelinkOverlays(g_numBodyOverlays, BODY_NODE, g_numSpellBodyOverlays, BODY_NODE_SPELL, refr, boneTree, resultNode);
	}
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands)
	{
		RelinkOverlays(g_numHandOverlays, HAND_NODE, g_numSpellHandOverlays, HAND_NODE_SPELL, refr, boneTree, resultNode);
	}
	if ((armorMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet && (addonMask & (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet) == (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet)
	{
		RelinkOverlays(g_numFeetOverlays, FEET_NODE, g_numSpellFeetOverlays, FEET_NODE_SPELL, refr, boneTree, resultNode);
	}
}

void OverlayInterface::RevertOverlay(RE::TESObjectREFR * reference, const char* nodeName, skee_u32 armorMask, skee_u32 addonMask, bool resetDiffuse, bool immediate)
{
	if(!reference)
		return;

	if (!immediate) {
		SKEE_AddTask(g_task, new SKSETaskRevertOverlay(reference, nodeName, armorMask, addonMask, resetDiffuse));
	}
	else {
		SKSETaskRevertOverlay(reference, nodeName, armorMask, addonMask, resetDiffuse).Run();
	}
	
}

void OverlayInterface::EraseOverlays(RE::TESObjectREFR * reference, bool immediate)
{
	RevertOverlays(reference, true, immediate);

	std::lock_guard<std::recursive_mutex> locker(overlays.m_lock);
	overlays.m_data.erase(reference->formID);
}

void OverlayInterface::RevertOverlays(RE::TESObjectREFR * reference, bool resetDiffuse, bool immediate)
{
	if(!reference)
		return;

	if (!immediate) {
		SKEE_AddTask(g_task, new SKSETaskRevertOverlays(reference, resetDiffuse));
	}
	else {
		SKSETaskRevertOverlays(reference, resetDiffuse).Run();
	}
}

void OverlayInterface::RevertHeadOverlay(RE::TESObjectREFR * reference, const char* nodeName, skee_u32 partType, skee_u32 shaderType, bool resetDiffuse, bool immediate)
{
	if(!reference)
		return;

	if (!immediate) {
		SKEE_AddTask(g_task, new SKSETaskRevertFaceOverlay(reference, nodeName, static_cast<RE::BGSHeadPart::HeadPartType>(partType), static_cast<RE::BSShaderMaterial::Feature>(shaderType), resetDiffuse));
	}
	else {
		SKSETaskRevertFaceOverlay(reference, nodeName, static_cast<RE::BGSHeadPart::HeadPartType>(partType), static_cast<RE::BSShaderMaterial::Feature>(shaderType), resetDiffuse).Run();
	}
}

void OverlayInterface::RevertHeadOverlays(RE::TESObjectREFR * reference, bool resetDiffuse, bool immediate)
{
	if(!reference)
		return;

	// Face
	if (!immediate)
	{
		for (std::uint32_t i = 0; i < g_numFaceOverlays; i++)
		{
			SKEE_AddTask(g_task, new SKSETaskRevertFaceOverlay(reference, std::format(FACE_NODE, i).c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, resetDiffuse));
		}
		for (std::uint32_t i = 0; i < g_numSpellFaceOverlays; i++)
		{
			SKEE_AddTask(g_task, new SKSETaskRevertFaceOverlay(reference, std::format(FACE_NODE_SPELL, i).c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, resetDiffuse));
		}
	}
	else
	{
		for (std::uint32_t i = 0; i < g_numFaceOverlays; i++)
		{
			SKSETaskRevertFaceOverlay(reference, std::format(FACE_NODE, i).c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, resetDiffuse).Run();
		}
		for (std::uint32_t i = 0; i < g_numSpellFaceOverlays; i++)
		{
			SKSETaskRevertFaceOverlay(reference, std::format(FACE_NODE_SPELL, i).c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, resetDiffuse).Run();
		}
	}
	
}

bool OverlayInterface::HasOverlays(RE::TESObjectREFR * reference)
{
	if (!reference)
		return false;
	if(reference == RE::PlayerCharacter::GetSingleton()) // Always true for the player
		return true;

	RE::ObjectRefHandle target;
	{
		std::lock_guard locker(overlays.m_lock);
		auto it = overlays.m_data.find(reference->formID);
		if (it == overlays.m_data.end())
			return false;
		target = it->second;
	}
	return target ? target.get().get() == reference : RE::TESForm::LookupByID(reference->formID) == reference;
}

class SKSETaskReconcileOverlays final
{
public:
	SKSETaskReconcileOverlays(OverlayInterface::OverlayHandleId targetId, std::uint64_t ticket) :
		m_targetId(targetId), m_ticket(ticket)
	{}

	void Run()
	{
		g_overlayInterface.RunOverlayWork(m_targetId, m_ticket, false);
	}

	void Dispose()
	{
		delete this;
	}

private:
	OverlayInterface::OverlayHandleId m_targetId;
	std::uint64_t m_ticket;
};

void OverlayInterface::RemoveOverlays(RE::TESObjectREFR * reference, bool immediate)
{
	RequestOverlayWork(reference, OverlayRequest::Remove, immediate);
}

void OverlayInterface::AddOverlays(RE::TESObjectREFR * reference, bool immediate)
{
	RequestOverlayWork(reference, OverlayRequest::Add, immediate);
}

void OverlayInterface::QueueOverlayBuild(RE::TESObjectREFR* reference, bool immediate)
{
	RequestOverlayWork(reference, OverlayRequest::Refresh, immediate);
}

void OverlayInterface::RequestOverlayWork(RE::TESObjectREFR* reference, OverlayRequest request, bool immediate)
{
	if (!reference)
		return;

	const bool isPlayer = reference == RE::PlayerCharacter::GetSingleton();
	if (isPlayer && request != OverlayRequest::Refresh)
		return;

	const auto formId = reference->formID;
	const auto target = reference->CreateRefHandle();
	const auto targetId = target.native_handle();
	std::uint64_t ticket;
	{
		std::lock_guard locker(overlays.m_lock);
		// Check the registry at acceptance, so an older Add cannot replace a
		// newer registration while waiting for the membership lock.
		if (RE::TESForm::LookupByID(formId) != reference)
			return;

		auto member = overlays.m_data.find(formId);
		const bool differentMember = member != overlays.m_data.end() && member->second && member->second != target;
		switch (request) {
		case OverlayRequest::Add:
			overlays.m_data.insert_or_assign(formId, target);
			break;
		case OverlayRequest::Remove:
			if (differentMember)
				return;
			if (member != overlays.m_data.end())
				overlays.m_data.erase(member);
			break;
		case OverlayRequest::Refresh:
			if (isPlayer)
				break;
			if (member == overlays.m_data.end() || differentMember)
				return;
			member->second = target;
			break;
		}
		if (!target)
			return;

		// Keep scene work for different references with the same FormID apart.
		auto& work = m_overlayWork[targetId];
		ticket = work.ticket = ++m_overlayWorkTicket;
		work.formId = formId;
		work.action = request == OverlayRequest::Remove ? OverlayAction::Detach : OverlayAction::Build;
		work.resume = OverlayResume::None;
		work.target = target;
	}
	m_overlayWorkChanged.notify_all();

	// SKSE can hold its queue lock while running tasks. Submit without m_lock.
	if (!immediate) {
		SKEE_AddTask(g_task, new SKSETaskReconcileOverlays(targetId, ticket));
	}
	else {
		RunOverlayWork(targetId, ticket, true);
	}
}

void OverlayInterface::RunOverlayWork(OverlayHandleId targetId, std::uint64_t ticket, bool immediate)
{
	const auto caller = std::this_thread::get_id();
	std::unique_lock lock(overlays.m_lock);
	auto it = m_overlayWork.end();
	for (;;) {
		it = m_overlayWork.find(targetId);
		if (it == m_overlayWork.end() || it->second.ticket != ticket)
			return;
		auto& work = it->second;
		if (work.runner == std::thread::id{}) {
			work.runner = caller;
			break;
		}
		if (immediate && work.runner == caller) {
			// A callback cannot wait for the scene operation that called it.
			work.resume = OverlayResume::Inline;
			return;
		}
		if (!immediate || overlayInstallCallbackDepth != 0 || skee::DeferredTaskSubmission::InLockedBatch()) {
			// Do not wait under the SKSE queue, install-callback or actor-update lock.
			// The active caller republishes this ticket to SKSE.
			work.resume = OverlayResume::Queue;
			return;
		}
		m_overlayWorkChanged.wait(lock);
	}

	std::exception_ptr failure;
	do {
		const auto action = it->second.action;
		const auto target = it->second.target;
		const auto member = overlays.m_data.find(it->second.formId);
		const bool registered = member != overlays.m_data.end() && (!member->second || member->second == target);
		it->second.ticket = 0;
		it->second.resume = OverlayResume::None;
		lock.unlock();
		try {
			// Keep the accepted reference alive through every slot mutation.
			auto resolved = target ? target.get() : RE::NiPointer<RE::TESObjectREFR>{};
			auto* reference = resolved.get();
			const bool isPlayer = reference == RE::PlayerCharacter::GetSingleton();
			if (reference && (isPlayer ? action != OverlayAction::Detach : (action == OverlayAction::Build) == registered)) {
				if (action == OverlayAction::Build) {
					UpdateOverlayNodes(reference);
				} else if (action == OverlayAction::Reset) {
					SKSETaskRevertOverlays(reference, true, OverlayResetScope::PreviousMember).Run(reference);
				} else {
					DetachOverlayNodes(reference);
				}
			}
		} catch (...) {
			if (!failure)
				failure = std::current_exception();
		}
		lock.lock();
		// Revert keeps running entries, and requests can rehash the map.
		it = m_overlayWork.find(targetId);
	} while (it->second.resume == OverlayResume::Inline);

	const auto retry = it->second.resume == OverlayResume::Queue ? it->second.ticket : 0;
	if (it->second.ticket == 0) {
		m_overlayWork.erase(it);
	} else {
		it->second.runner = {};
		it->second.resume = OverlayResume::None;
	}
	lock.unlock();
	m_overlayWorkChanged.notify_all();
	if (retry != 0)
		SKEE_AddTask(g_task, new SKSETaskReconcileOverlays(targetId, retry));
	if (failure)
		std::rethrow_exception(failure);
}

void OverlayInterface::Revert()
{
	std::vector<std::pair<OverlayHandleId, std::uint64_t>> resets;
	{
		std::lock_guard locker(overlays.m_lock);
		for (auto it = m_overlayWork.begin(); it != m_overlayWork.end();) {
			auto& work = it->second;
			// Revert can replace a pending build, but the actor's membership
			// may already be gone when a detach or reset is still queued.
			if (work.ticket != 0 && work.action != OverlayAction::Build) {
				++it;
			} else if (work.runner == std::thread::id{}) {
				it = m_overlayWork.erase(it);
			} else {
				work.ticket = 0;
				work.resume = OverlayResume::None;
				++it;
			}
		}
		resets.reserve(overlays.m_data.size());
		for (const auto& [formId, target] : overlays.m_data) {
			if (!target)
				continue;
			const auto targetId = target.native_handle();
			auto& work = m_overlayWork[targetId];
			work.ticket = ++m_overlayWorkTicket;
			work.formId = formId;
			work.action = OverlayAction::Reset;
			work.resume = OverlayResume::None;
			work.target = target;
			resets.emplace_back(targetId, work.ticket);
		}
		overlays.m_data.clear();
	}
	m_overlayWorkChanged.notify_all();

	for (const auto& [targetId, ticket] : resets) {
		SKEE_AddTask(g_task, new SKSETaskReconcileOverlays(targetId, ticket));
	}
}

void OverlayInterface::BeginSaveLoad()
{
	std::lock_guard locker(overlays.m_lock);
	m_membersBeforeSaveLoad.clear();
	if (!g_playerOnly)
		return;

	m_membersBeforeSaveLoad.reserve(overlays.m_data.size());
	for (const auto& [formId, target] : overlays.m_data) {
		if (target)
			m_membersBeforeSaveLoad.emplace_back(formId, target);
	}
}

void OverlayInterface::FinishSaveLoad(bool loaded)
{
	std::vector<std::pair<OverlayHandleId, std::uint64_t>> detaches;
	{
		std::lock_guard locker(overlays.m_lock);
		// In the all-actors mode, an absent membership row is not a removal.
		if (!loaded || !g_playerOnly) {
			m_membersBeforeSaveLoad.clear();
			return;
		}

		for (const auto& [formId, target] : m_membersBeforeSaveLoad) {
			auto member = overlays.m_data.find(formId);
			// An unbound restored row still represents saved membership.
			if (member != overlays.m_data.end() && (!member->second || member->second == target))
				continue;

			const auto targetId = target.native_handle();
			auto& work = m_overlayWork[targetId];
			if (work.ticket != 0 && work.action == OverlayAction::Detach)
				continue;

			work.ticket = ++m_overlayWorkTicket;
			work.formId = formId;
			work.action = OverlayAction::Detach;
			work.resume = OverlayResume::None;
			work.target = target;
			detaches.emplace_back(targetId, work.ticket);
		}
		m_membersBeforeSaveLoad.clear();
	}

	if (detaches.empty())
		return;

	m_overlayWorkChanged.notify_all();
	SKSE::log::info("Overlay save load: queued retained-scene cleanup for {} former NPC members", detaches.size());
	for (const auto& [targetId, ticket] : detaches) {
		SKEE_AddTask(g_task, new SKSETaskReconcileOverlays(targetId, ticket));
	}
}

std::string & OverlayInterface::GetDefaultTexture()
{
	return defaultTexture;
}

void OverlayInterface::SetDefaultTexture(const std::string & newTexture)
{
	defaultTexture = newTexture;
}

skee_u32 OverlayInterface::GetOverlayCount(OverlayType type, OverlayLocation location)
{
	if (type == OverlayType::Normal) {
		switch (location) {
		case OverlayLocation::Body:	return g_numBodyOverlays;
		case OverlayLocation::Hand: return g_numHandOverlays;
		case OverlayLocation::Feet: return g_numFeetOverlays;
		case OverlayLocation::Face: return g_numFaceOverlays;
		}
	} else if (type == OverlayType::Spell) {
		switch (location) {
		case OverlayLocation::Body:	return g_numSpellBodyOverlays;
		case OverlayLocation::Hand: return g_numSpellHandOverlays;
		case OverlayLocation::Feet: return g_numSpellFeetOverlays;
		case OverlayLocation::Face: return g_numSpellFaceOverlays;
		}
	}
	return 0;
}

const char* OverlayInterface::GetOverlayFormat(OverlayType type, OverlayLocation location)
{
	if (type == OverlayType::Normal) {
		switch (location) {
		case OverlayLocation::Body:	return BODY_NODE;
		case OverlayLocation::Hand: return HAND_NODE;
		case OverlayLocation::Feet: return FEET_NODE;
		case OverlayLocation::Face: return FACE_NODE;
		}
	}
	else if (type == OverlayType::Spell) {
		switch (location) {
		case OverlayLocation::Body:	return BODY_NODE_SPELL;
		case OverlayLocation::Hand: return HAND_NODE_SPELL;
		case OverlayLocation::Feet: return FEET_NODE_SPELL;
		case OverlayLocation::Face: return FACE_NODE_SPELL;
		}
	}
	return nullptr;
}

bool OverlayInterface::RegisterInstallCallback(const char* key, OverlayInstallCallback cb)
{
	std::lock_guard<std::recursive_mutex> locker(m_callbacks.m_lock);
	auto it = m_callbacks.m_data.emplace(key, cb);
	return it.second;
}

bool OverlayInterface::UnregisterInstallCallback(const char* key)
{
	std::lock_guard<std::recursive_mutex> locker(m_callbacks.m_lock);
	size_t before = m_callbacks.m_data.size();
	m_callbacks.m_data.erase(key);
	return before != m_callbacks.m_data.size();
}

void OverlayHolder::Save(SKSE::SerializationInterface * intfc, std::uint32_t kVersion)
{
	std::lock_guard<std::recursive_mutex> locker(m_lock);
	for(auto it = m_data.begin(); it != m_data.end(); ++it)
	{
		if (!intfc->OpenRecord('AOVL', kVersion)) {
			SKSE::log::error("{} - Failed to open record", __FUNCTION__);
		}

		std::uint64_t handle = it->first;
		intfc->WriteRecordData(&handle, sizeof(handle));
	}
}

bool OverlayHolder::Load(SKSE::SerializationInterface * intfc, std::uint32_t kVersion)
{
	bool error = false;

	std::uint64_t handle = 0;
	// Key
	if (!intfc->ReadRecordData(&handle, sizeof(handle)))
	{
		SKSE::log::error("{} - Error loading overlay actor", __FUNCTION__);
		error = true;
		return error;
	}

	std::uint64_t newHandle = 0;
	// Skip if handle is no longer valid.
	if (!ResolveAnyHandle(intfc, handle, &newHandle)) {
		return error;
	}

	std::uint32_t formId = newHandle & 0xFFFFFFFF;
	auto* form = RE::TESForm::LookupByID(formId);
	auto* actor = form ? form->As<RE::Actor>() : nullptr;
	auto target = actor ? actor->CreateRefHandle() : RE::ObjectRefHandle{};

#ifdef _DEBUG
	SKSE::log::debug("{} - Loading overlay for %016llX", __FUNCTION__, newHandle);
#endif

	{
		std::lock_guard<std::recursive_mutex> locker(m_lock);
		m_data.insert_or_assign(formId, target);
	}

	// FlushLocked can request overlay work while holding the actor-update lock.
	g_actorUpdateManager.AddOverlayUpdate(formId);

	return error;
}

void OverlayInterface::Save(SKSE::SerializationInterface * intfc, std::uint32_t kVersion)
{
	overlays.Save(intfc, kVersion);
}

bool OverlayInterface::Load(SKSE::SerializationInterface * intfc, std::uint32_t kVersion)
{
#ifdef _DEBUG
	SKSE::log::debug("{} Loading Overlays...", __FUNCTION__);
#endif
	return overlays.Load(intfc, kVersion);
}

bool OverlayInterface::BindOverlayActorOnAttach(RE::TESObjectREFR* reference)
{
	if (!reference)
		return false;
	if (reference == RE::PlayerCharacter::GetSingleton())
		return true;

	RE::ObjectRefHandle target;
	{
		std::lock_guard locker(overlays.m_lock);
		auto it = overlays.m_data.find(reference->formID);
		if (it == overlays.m_data.end())
			return false;
		// A saved reference can be unavailable until its first 3D attachment.
		if (!it->second) {
			if (RE::TESForm::LookupByID(reference->formID) != reference)
				return false;
			it->second = reference->CreateRefHandle();
		}
		target = it->second;
	}
	return !target || target.get().get() == reference;
}

void OverlayInterface::OnAttach(RE::TESObjectREFR * refr, RE::TESObjectARMO * armor, RE::TESObjectARMA * addon, RE::NiAVObject * object, bool isFirstPerson, RE::NiNode * skeleton, RE::NiNode * root)
{
	if (refr && (BindOverlayActorOnAttach(refr) || !g_playerOnly))
	{
		if (g_actorUpdateManager.isReverting() || g_actorUpdateManager.isNewGame())
		{
			g_actorUpdateManager.AddOverlayUpdate(refr->formID);
		}
		else
		{
			std::uint32_t armorMask = armor->GetSlotMask().underlying();
			std::uint32_t addonMask = addon->GetSlotMask().underlying();
			BuildOverlays(armorMask, addonMask, refr, root, object);
		}
	}
}

void OverlayInterface::Visit(std::function<void(std::uint32_t)> visitor)
{
	std::lock_guard<std::recursive_mutex> locker(overlays.m_lock);
	for(const auto& overlay : overlays.m_data)
	{
		visitor(overlay.first);
	}
}

void OverlayInterface::PrintDiagnostics()
{
	Console_Print("OverlayInterface Diagnostics:");
	std::lock_guard<std::recursive_mutex> locker(overlays.m_lock);
	Console_Print("\t%llu actors with overlays", overlays.m_data.size());
}

void OverlayInterface::UpdateOverlayNodes(RE::TESObjectREFR* reference)
{
	if (!g_enableOverlays)
		return;

	// Body
	for (std::uint32_t i = 0; i < g_numBodyOverlays; i++)
	{
		auto nodeName = std::format(BODY_NODE, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), BODY_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody).Run(reference);
	}
	for (std::uint32_t i = 0; i < g_numSpellBodyOverlays; i++)
	{
		auto nodeName = std::format(BODY_NODE_SPELL, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), BODY_MAGIC_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody).Run(reference);
	}

	// Hand
	for (std::uint32_t i = 0; i < g_numHandOverlays; i++)
	{
		auto nodeName = std::format(HAND_NODE, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), HAND_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands).Run(reference);
	}
	for (std::uint32_t i = 0; i < g_numSpellHandOverlays; i++)
	{
		auto nodeName = std::format(HAND_NODE_SPELL, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), HAND_MAGIC_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands).Run(reference);
	}

	// Feet
	for (std::uint32_t i = 0; i < g_numFeetOverlays; i++)
	{
		auto nodeName = std::format(FEET_NODE, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), FEET_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet).Run(reference);
	}
	for (std::uint32_t i = 0; i < g_numSpellFeetOverlays; i++)
	{
		auto nodeName = std::format(FEET_NODE_SPELL, i);
		SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
		SKSETaskInstallOverlay(reference, nodeName.c_str(), FEET_MAGIC_MESH, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet).Run(reference);
	}

	// Face
	if (g_enableFaceOverlays)
	{
		for (std::uint32_t i = 0; i < g_numFaceOverlays; i++)
		{
			auto nodeName = std::format(FACE_NODE, i);
			SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
			SKSETaskInstallFaceOverlay(reference, nodeName.c_str(), FACE_MESH, RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen).Run(reference);
		}
		for (std::uint32_t i = 0; i < g_numSpellFaceOverlays; i++)
		{
			auto nodeName = std::format(FACE_NODE_SPELL, i);
			SKSETaskUninstallOverlay(reference, nodeName.c_str()).Run(reference);
			SKSETaskInstallFaceOverlay(reference, nodeName.c_str(), FACE_MAGIC_MESH, RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen).Run(reference);
		}
	}
}

void OverlayInterface::DetachOverlayNodes(RE::TESObjectREFR* reference)
{
	auto* actor = reference->As<RE::Actor>();
	if (!actor)
		return;

	// Explicit removal has already cleared membership. The uninstall task used
	// by a refresh requires membership, so detach these slots directly.
	VisitSkeletalRoots(actor, [&](RE::NiNode* root, bool) {
		auto uninstall = [&](const char* format, std::uint32_t count) {
			for (std::uint32_t i = 0; i < count; ++i) {
				auto nodeName = std::vformat(format, std::make_format_args(i));
				UninstallOverlay(nodeName.c_str(), actor, root);
			}
		};
		uninstall(BODY_NODE, g_numBodyOverlays);
		uninstall(BODY_NODE_SPELL, g_numSpellBodyOverlays);
		uninstall(HAND_NODE, g_numHandOverlays);
		uninstall(HAND_NODE_SPELL, g_numSpellHandOverlays);
		uninstall(FEET_NODE, g_numFeetOverlays);
		uninstall(FEET_NODE_SPELL, g_numSpellFeetOverlays);
		uninstall(FACE_NODE, g_numFaceOverlays);
		uninstall(FACE_NODE_SPELL, g_numSpellFaceOverlays);
	});
}

void SKSETaskRevertOverlays::Run()
{
	RE::TESForm* form = RE::TESForm::LookupByID(m_formId);
	Run(form ? form->As<RE::TESObjectREFR>() : nullptr);
}

void SKSETaskRevertOverlays::Run(RE::TESObjectREFR* reference)
{
	if (reference)
	{
		for (std::uint32_t i = 0; i < g_numBodyOverlays; i++)
		{
			auto nodeName = std::format(BODY_NODE, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, m_resetDiffuse, m_scope).Run(reference);
		}
		for (std::uint32_t i = 0; i < g_numSpellBodyOverlays; i++)
		{
			auto nodeName = std::format(BODY_NODE_SPELL, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kBody, m_resetDiffuse, m_scope).Run(reference);
		}

		// Hand
		for (std::uint32_t i = 0; i < g_numHandOverlays; i++)
		{
			auto nodeName = std::format(HAND_NODE, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, m_resetDiffuse, m_scope).Run(reference);
		}
		for (std::uint32_t i = 0; i < g_numSpellHandOverlays; i++)
		{
			auto nodeName = std::format(HAND_NODE_SPELL, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kHands, m_resetDiffuse, m_scope).Run(reference);
		}

		// Feet
		for (std::uint32_t i = 0; i < g_numFeetOverlays; i++)
		{
			auto nodeName = std::format(FEET_NODE, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, m_resetDiffuse, m_scope).Run(reference);
		}
		for (std::uint32_t i = 0; i < g_numSpellFeetOverlays; i++)
		{
			auto nodeName = std::format(FEET_NODE_SPELL, i);
			SKSETaskRevertOverlay(reference, nodeName.c_str(), (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, (std::uint32_t)RE::BGSBipedObjectForm::BipedObjectSlot::kFeet, m_resetDiffuse, m_scope).Run(reference);
		}

		// Face
		for (std::uint32_t i = 0; i < g_numFaceOverlays; i++)
		{
			auto nodeName = std::format(FACE_NODE, i);
			SKSETaskRevertFaceOverlay(reference, nodeName.c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, m_resetDiffuse, m_scope).Run(reference);
		}
		for (std::uint32_t i = 0; i < g_numSpellFaceOverlays; i++)
		{
			auto nodeName = std::format(FACE_NODE_SPELL, i);
			SKSETaskRevertFaceOverlay(reference, nodeName.c_str(), RE::BGSHeadPart::HeadPartType::kFace, RE::BSShaderMaterial::Feature::kFaceGen, m_resetDiffuse, m_scope).Run(reference);
		}
	}
}

void SKSETaskRevertOverlays::Dispose()
{
	delete this;
}

SKSETaskRevertOverlays::SKSETaskRevertOverlays(RE::TESObjectREFR* refr, bool resetDiffuse, OverlayResetScope scope)
{
	m_formId = refr->formID;
	m_resetDiffuse = resetDiffuse;
	m_scope = scope;
}
