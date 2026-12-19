#include "RaceSexMenuVRKeyboard.h"
#include "MenuConfiguration.h"
#include "RaceSexMenuVRKeyboardPolicy.h"
#include "VRRuntime.h"

#if defined(ENABLE_SKYRIM_VR)
#include <Windows.h>
#include "RE/B/BSOpenVR.h"
#include "RE/G/GFxFunctionHandler.h"
#include "RE/G/GFxMovieView.h"
#include "RE/G/GFxValue.h"
#include "RE/R/RaceSexMenu.h"
#include "RE/U/UI.h"
#include <array>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>

namespace
{
	using Clock = std::chrono::steady_clock;
	constexpr auto kKeyboardTimeout = std::chrono::minutes(5);
	constexpr auto kFrameNoEventTimeout = std::chrono::seconds(30);
	constexpr std::uint32_t kMaximumTextBytes = 255;
	using namespace SKEE::VR::KeyboardPolicy;
	struct Session
	{
		RE::GFxMovie* owner{}; // identity only; never dereferenced or retained as a GFx object
		vr::IVROverlay* overlay{};
		vr::VROverlayHandle_t handle{ vr::k_ulOverlayHandleInvalid };
		std::uint32_t id{};
		bool ownsKeyboard{};
		bool streamed{};
		bool compact{};
		bool summoner{};
		CompactInputState compactInput;
		bool diagnostics{};
		unsigned polls{}, chars{}, emptyChars{}, foreignEvents{}, details{}, otherEvents{}, readbackFailures{};
		unsigned staleCloses{}, untaggedChars{}, eventEdits{};
		std::string lastTracedPayload;
		Clock::time_point lastTracedChar{};
		std::string status{ "idle" };
		std::string text;
		std::string error;
		Clock::time_point opened, deadline;
	};
	Session g_session;
	std::uint32_t g_nextId{};
	std::mutex g_keyboardMutex;

	bool IsCurrentMovie(RE::GFxMovie* a_movie)
	{
		auto* ui = RE::UI::GetSingleton();
		auto menu = ui ? ui->GetMenu<RE::RaceSexMenu>() : nullptr;
		return menu && menu->uiMovie.get() == a_movie;
	}

	void ReleaseOverlay()
	{
		// Only a successful keyboard open gives us dismissal ownership.
		if (g_session.overlay && g_session.handle != vr::k_ulOverlayHandleInvalid) {
			if (g_session.ownsKeyboard) g_session.overlay->HideKeyboard();
			g_session.overlay->DestroyOverlay(g_session.handle);
		}
		g_session.ownsKeyboard = false;
		g_session.handle = vr::k_ulOverlayHandleInvalid;
		g_session.overlay = nullptr;
	}

	void Finish(const char* a_status, const char* a_error = "")
	{
		if (g_session.diagnostics) {
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_session.opened).count();
			SKSE::log::info("RaceMenu VR keyboard diagnostic session={} end={} reason={} elapsed_ms={} polls={} "
				"char_events={} empty_char_events={} foreign_events={} other_events={} readback_failures={} draft_bytes={} "
				"edited={} incomplete_event_input={} stale_closes={} untagged_chars={} event_edits={}",
				g_session.id, a_status, a_error, elapsed, g_session.polls, g_session.chars, g_session.emptyChars,
				g_session.foreignEvents, g_session.otherEvents, g_session.readbackFailures, g_session.text.size(),
				g_session.compactInput.edited, g_session.compactInput.missingPayload, g_session.staleCloses,
				g_session.untaggedChars, g_session.eventEdits);
		}
		ReleaseOverlay();
		g_session.status = a_status;
		g_session.error = a_error;
		SKSE::log::info("RaceMenu VR keyboard {}: {} ({})", g_session.id, a_status, a_error);
	}

	std::string DescribeHeadsetProperty(vr::IVRSystem* system, vr::ETrackedDeviceProperty property)
	{
		if (!system) return "no_system";
		std::array<char, 128> value{};
		vr::ETrackedPropertyError error{};
		const auto size = system->GetStringTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, property,
			value.data(), static_cast<std::uint32_t>(value.size()), &error);
		if (error != vr::TrackedProp_Success) return "property_error_" + std::to_string(static_cast<int>(error));
		if (size == 0 || size > value.size() || value[size - 1] != '\0') return "unavailable";
		std::string result(value.data(), size - 1);
		for (auto& ch : result) {
			if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) ch = '?';
		}
		return result;
	}

	void TraceEvent(const vr::VREvent_t& event, std::string_view chunk, const KeyReadback* readback,
		const char* decision)
	{
		if (!g_session.diagnostics || g_session.details >= 64) return;
		++g_session.details;
		const auto now = Clock::now();
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_session.opened).count();
		const bool character = event.eventType == vr::VREvent_KeyboardCharInput;
		const bool recordPayload = character && event.data.keyboard.uUserValue == g_session.id;
		const auto gap = recordPayload && g_session.lastTracedChar != Clock::time_point{} ?
			std::chrono::duration_cast<std::chrono::milliseconds>(now - g_session.lastTracedChar).count() : -1;
		const bool samePayload = recordPayload && !chunk.empty() && chunk == g_session.lastTracedPayload;
		if (recordPayload) {
			g_session.lastTracedChar = now;
			g_session.lastTracedPayload = chunk;
		}
		SKSE::log::info("RaceMenu VR keyboard diagnostic session={} queue=overlay poll={} elapsed_ms={} event={} "
			"token={} age_ms={:.1f} gap_ms={} chunk_bytes={} same_payload={} readback={} read_count={} read_bytes={} "
			"read_kind={} draft_bytes={} decision={}",
			g_session.id, g_session.polls, elapsed, event.eventType, event.data.keyboard.uUserValue,
			event.eventAgeSeconds * 1000, gap, chunk.size(), samePayload, readback ? readback->status : "skipped",
			readback ? readback->count : 0, readback ? readback->bytes : 0,
			readback ? ReadbackKind(*readback) : "skipped", g_session.text.size(), decision);
	}

	KeyReadback ReadOverlayBuffer()
	{
		auto readback = ReadKeyBuffer([](char* text, std::uint32_t capacity) {
			return g_session.overlay->GetKeyboardText(text, capacity);
		});
		if (!readback.valid) ++g_session.readbackFailures;
		return readback;
	}

	bool RefreshBufferedDraft()
	{
		using SKEE::VR::KeyboardPolicy::BufferResult;
		const auto result = SKEE::VR::KeyboardPolicy::ReadBufferedDraft(g_session.streamed, g_session.text,
			[](char* text, std::uint32_t capacity) { return g_session.overlay->GetKeyboardText(text, capacity); });
		if (result == BufferResult::TooLong || result == BufferResult::Invalid) {
			Finish("unavailable", result == BufferResult::TooLong ? "text_exceeds_byte_budget" : "invalid_utf8");
			return false;
		}
		return true;
	}

	bool IsKeyboardEvent(const vr::VREvent_t& event)
	{
		return event.eventType == vr::VREvent_KeyboardCharInput ||
			event.eventType == vr::VREvent_KeyboardDone ||
			event.eventType == vr::VREvent_KeyboardClosed;
	}

	bool UsesFrameRoute()
	{
		return g_session.compact || g_session.summoner;
	}

	bool IsOwnedEvent(const vr::VREvent_t& event)
	{
		const auto token = event.data.keyboard.uUserValue;
		if (KeyboardEventBelongs(token, g_session.id, UsesFrameRoute())) return true;
		++g_session.foreignEvents;
		if (event.eventType == vr::VREvent_KeyboardClosed) ++g_session.staleCloses;
		if (token == 0 && event.eventType == vr::VREvent_KeyboardCharInput) {
			++g_session.untaggedChars;
			g_session.compactInput.missingPayload = true;
		}
		TraceEvent(event, {}, nullptr, "ignored_unowned_event");
		return false;
	}

	void ProcessCharacter(const vr::VREvent_t& event, const KeyReadback* readback)
	{
		const auto& input = event.data.keyboard.cNewInput;
		const auto* end = static_cast<const char*>(std::memchr(input, '\0', sizeof(input)));
		const std::string_view chunk(input, end ? static_cast<std::size_t>(end - input) : sizeof(input));
		++g_session.chars;
		if (chunk.empty()) ++g_session.emptyChars;
		if (UsesFrameRoute()) {
			const auto edit = EditCompactDraft(g_session.text, g_session.compactInput, chunk);
			if (edit == CompactEdit::Applied) ++g_session.eventEdits;
			const char* decision = "ignored_event_payload";
			if (edit == CompactEdit::Applied) decision = "event_payload_applied";
			else if (edit == CompactEdit::PayloadMissing) decision = "missing_event_payload";
			else if (edit != CompactEdit::Ignored) decision = "event_payload_rejected";
			TraceEvent(event, chunk, readback, decision);
			if (edit == CompactEdit::Cancel) Finish("cancelled", "escape");
			else if (edit == CompactEdit::Invalid) Finish("unavailable", "invalid_compact_input");
			else if (edit == CompactEdit::TooLong) g_session.error = "text_exceeds_byte_budget";
			else if (edit == CompactEdit::Applied) g_session.error.clear();
			return;
		}
		if (g_session.streamed && !chunk.empty()) {
			const auto edit = EditDraft(g_session.text, chunk);
			if (edit == EditResult::Applied) ++g_session.eventEdits;
			TraceEvent(event, chunk, readback,
				edit == EditResult::Applied ? "streamed_edit_applied" : "streamed_edit_rejected");
			if (edit == EditResult::Cancel) Finish("cancelled");
			else if (edit == EditResult::Invalid) Finish("unavailable", "invalid_character_input");
			else g_session.error = edit == EditResult::TooLong ? "text_exceeds_byte_budget" : "";
			return;
		}
		TraceEvent(event, chunk, readback, "no_streamed_edit");
	}

	void ProcessEvent(const vr::VREvent_t& event)
	{
		if (event.eventType == vr::VREvent_KeyboardClosed) {
			TraceEvent(event, {}, nullptr, "cancel_current_session");
			Finish("cancelled", UsesFrameRoute() ? "keyboard_closed" : "");
			return;
		}

		// Global keyboard readbacks have no event provenance. This includes
		// the Summoner buffer, which its hook may have changed before this
		// poll returned. Readbacks here can help diagnose either runtime only.
		const bool traceRead = g_session.diagnostics && g_session.streamed && g_session.details < 64;
		const auto snapshot = traceRead ? ReadOverlayBuffer() : KeyReadback{};
		const auto* readback = traceRead ? &snapshot : nullptr;
		if (event.eventType == vr::VREvent_KeyboardCharInput) {
			ProcessCharacter(event, readback);
			return;
		}

		const bool incomplete = UsesFrameRoute() && !g_session.compactInput.CanAccept();
		TraceEvent(event, {}, readback, incomplete ? "incomplete_event_input" : "done");
		if (incomplete) {
			Finish("unavailable", "frame_input_unverified");
			return;
		}
		// Native buffered mode uses the complete buffer; streamed modes own their own draft.
		if (RefreshBufferedDraft()) Finish("accepted");
	}

	void Poll()
	{
		if (g_session.status != "pending") return;
		if (!IsCurrentMovie(g_session.owner)) {
			Finish("cancelled", "menu_closed");
			return;
		}
		if (Clock::now() >= g_session.deadline) {
			Finish("cancelled", "timeout");
			return;
		}
		// Consume only our overlay's queue, never the game's global event stream.
		++g_session.polls;
		vr::VREvent_t event{};
		for (unsigned i = 0; i < 32 && g_session.overlay->PollNextOverlayEvent(g_session.handle, &event, sizeof(event)); ++i) {
			if (!IsKeyboardEvent(event)) {
				++g_session.otherEvents;
				continue;
			}
			if (!IsOwnedEvent(event)) continue;
			ProcessEvent(event);
			if (g_session.status != "pending") return;
		}
		if (UsesFrameRoute() && !g_session.chars && Clock::now() - g_session.opened >= kFrameNoEventTimeout) {
			Finish("unavailable", "no_keyboard_events");
			return;
		}
		// OCU's buffered mode need not dispatch a CharInput event for each edit.
		// The existing UI timer polls this only while our own session is pending.
		RefreshBufferedDraft();
	}

	class KeyboardFunction final : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params& a_params) override
		{
			if (!a_params.retVal) return;
			std::uint32_t id{};
			std::string status, text, error;
			{
				std::scoped_lock lock(g_keyboardMutex);
				const auto operation = reinterpret_cast<std::uintptr_t>(a_params.userData);
				if (!IsCurrentMovie(a_params.movie)) {
					status = "unavailable";
					error = "not_current_racemenu";
				} else if (operation == 0) {
					// Reconcile a stale/expired owner before testing busy. Closing the
					// old movie can make its onUnload cancellation no longer callable.
					if (g_session.status == "pending") Poll();
					if (g_session.status == "pending") {
						status = "unavailable";
						error = "keyboard_busy";
					} else if (a_params.argCount != 2 || !a_params.args[0].IsString() || !a_params.args[1].IsString()) {
						status = "unavailable";
						error = "invalid_arguments";
					} else {
						const std::string kind = a_params.args[0].GetString();
						const std::string initial = a_params.args[1].GetString();
						if ((kind != "filter" && kind != "name") || initial.size() > kMaximumTextBytes || !IsValidUTF8(initial)) {
							status = "unavailable";
							error = "invalid_text_request";
						} else {
							g_session = Session{};
							g_session.owner = a_params.movie;
							if (++g_nextId == 0) ++g_nextId;
							g_session.id = g_nextId;
							g_session.text = initial;
							g_session.opened = Clock::now();
							const auto runtime = SKEE::VR::ActiveRuntime();
							g_session.streamed = SKEE::VR::UsesStreamedKeyboard(runtime);
							const bool requested = SKEE::MenuConfiguration::UseSteamFrameKeyboard();
							const bool summoner = GetModuleHandleW(L"FrameKeyboardSummoner.dll") != nullptr;
							g_session.compact = requested && runtime == SKEE::VR::Runtime::SteamVR && !summoner;
							g_session.summoner = requested && runtime == SKEE::VR::Runtime::SteamVR && summoner;
							g_session.diagnostics = requested || SKEE::MenuConfiguration::VRKeyboardDiagnostics();
							const auto* route = g_session.compact ? "plain_compact" : g_session.summoner ? "summoner_diagnostic" :
								g_session.streamed ? "overlay_streamed" : "overlay_buffered";
							auto* openVR = RE::BSOpenVR::GetSingleton();
							if (g_session.diagnostics) {
								auto* system = openVR && runtime == SKEE::VR::Runtime::SteamVR ? openVR->vrSystem : nullptr;
								SKSE::log::info("RaceMenu VR keyboard diagnostic session={} kind={} runtime={} route={} "
									"frame_requested={} summoner_loaded={} manufacturer=\"{}\" model=\"{}\" tracking=\"{}\" "
									"initial_bytes={} queue=overlay",
									g_session.id, kind, SKEE::VR::RuntimeName(runtime), route, requested, summoner,
									DescribeHeadsetProperty(system, vr::Prop_ManufacturerName_String),
									DescribeHeadsetProperty(system, vr::Prop_ModelNumber_String),
									DescribeHeadsetProperty(system, vr::Prop_TrackingSystemName_String), initial.size());
							}
							// Use Skyrim's active proxy: SteamVR or OpenComposite/OCU.
							g_session.overlay = openVR ? RE::BSOpenVR::GetIVROverlayFromContext(&openVR->vrContext) : nullptr;
							if (!g_session.overlay) {
								Finish("unavailable", "overlay_unavailable");
							} else {
								const auto key = "RaceMenuNGVR2.TextEntry." + std::to_string(g_session.id);
								const auto create = g_session.overlay->CreateOverlay(key.c_str(), "RaceMenu text entry", &g_session.handle);
								if (g_session.diagnostics) SKSE::log::info("RaceMenu VR keyboard diagnostic session={} create_result={}",
									g_session.id, static_cast<int>(create));
								if (create != vr::VROverlayError_None) {
									Finish("unavailable", "create_overlay_failed");
								} else {
									const auto* description = kind == "name" ? "Character name" : "Filter RaceMenu options";
									const bool minimal = g_session.streamed && !g_session.compact && !g_session.summoner;
									const auto shown = g_session.compact ?
										g_session.overlay->ShowKeyboard(vr::k_EGamepadTextInputModeNormal,
											vr::k_EGamepadTextInputLineModeSingleLine, description, kMaximumTextBytes,
											initial.c_str(), false, g_session.id) :
										g_session.overlay->ShowKeyboardForOverlay(g_session.handle,
											vr::k_EGamepadTextInputModeNormal, vr::k_EGamepadTextInputLineModeSingleLine,
											description, kMaximumTextBytes, initial.c_str(), minimal, g_session.id);
									if (g_session.diagnostics) SKSE::log::info("RaceMenu VR keyboard diagnostic session={} show_result={} minimal={}",
										g_session.id, static_cast<int>(shown), minimal);
									if (shown != vr::VROverlayError_None) {
										Finish("unavailable", "show_keyboard_failed");
									} else {
										g_session.ownsKeyboard = true;
										g_session.status = "pending";
										g_session.deadline = Clock::now() + kKeyboardTimeout;
                                        SKSE::log::info("RaceMenu VR keyboard {}: opened for {} ({}, runtime={}, route={}, "
                                            "frame_requested={}, summoner_loaded={}, diagnostics={})",
                                            g_session.id, kind, g_session.streamed ? "streamed" : "buffered",
                                            SKEE::VR::RuntimeName(runtime), route, requested, summoner, g_session.diagnostics);
									}
								}
							}
							id = g_session.id; status = g_session.status; text = g_session.text; error = g_session.error;
						}
					}
				} else if (a_params.argCount != 1 || !a_params.args[0].IsNumber() ||
					g_session.owner != a_params.movie || a_params.args[0].GetNumber() != g_session.id) {
					status = "unavailable";
					error = "stale_request";
				} else {
					if (operation == 2 && g_session.status == "pending") Finish("cancelled");
					else Poll();
					id = g_session.id; status = g_session.status; text = g_session.text; error = g_session.error;
				}
			}
			// Construct and return in the calling movie, after releasing the state lock.
			a_params.movie->CreateObject(a_params.retVal);
			a_params.retVal->SetMember("id", RE::GFxValue{ static_cast<double>(id) });
			for (const auto& [name, value] : { std::pair{ "status", status }, std::pair{ "text", text }, std::pair{ "error", error } }) {
				RE::GFxValue string;
				a_params.movie->CreateString(&string, value.c_str());
				a_params.retVal->SetMember(name, string);
			}
		}
	};
}

namespace SKEE::VR
{
	void RegisterRaceSexMenuKeyboard(RE::GFxMovieView* a_view, RE::GFxValue* a_root)
	{
		static RE::GPtr<KeyboardFunction> handler{ new KeyboardFunction{} };
		constexpr const char* names[]{ "BeginVRTextEntry", "PollVRTextEntry", "CancelVRTextEntry" };
		for (std::uintptr_t i = 0; i < 3; ++i) {
			RE::GFxValue function;
			a_view->CreateFunction(&function, handler.get(), reinterpret_cast<void*>(i));
			a_root->SetMember(names[i], function);
		}
	}
	void CancelRaceSexMenuKeyboard()
	{
		std::scoped_lock lock(g_keyboardMutex);
		if (g_session.status == "pending") Finish("cancelled", "menu_closed");
		g_session.owner = nullptr;
	}
}
#else
namespace SKEE::VR
{
	void RegisterRaceSexMenuKeyboard(RE::GFxMovieView*, RE::GFxValue*) {}
	void CancelRaceSexMenuKeyboard() {}
}
#endif
