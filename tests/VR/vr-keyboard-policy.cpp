#include "RaceSexMenuVRKeyboardPolicy.h"
#include <iostream>
#include <string>

int main()
{
	using SKEE::VR::KeyboardPolicy::IsValidUTF8;
	unsigned failures{};
	const auto check = [&](std::string_view text, bool expected, const char* name) {
		if (IsValidUTF8(text) != expected) { std::cerr << "FAIL " << name << '\n'; ++failures; }
	};
	check("", true, "empty");
	check("Prisoner", true, "ascii");
	check("\xC3\xA9", true, "two_byte");
	check("\xE2\x82\xAC", true, "three_byte");
	check("\xF0\x9F\x98\x80", true, "four_byte");
	check("\xF4\x8F\xBF\xBF", true, "maximum_scalar");
	check("\x80", false, "orphan_continuation");
	check("\xC0\x80", false, "overlong_two");
	check("\xE0\x80\x80", false, "overlong_three");
	check("\xF0\x80\x80\x80", false, "overlong_four");
	check("\xED\xA0\x80", false, "surrogate");
	check("\xF4\x90\x80\x80", false, "above_unicode_maximum");
	check("\xF5\x80\x80\x80", false, "invalid_lead");
	check("\xF0\x9F\x98", false, "truncated");
	check("\xE2\x28\xAC", false, "bad_continuation");
	std::string multi;
	for (unsigned i = 0; i < 128; ++i) multi += "\xC3\xA9";
	check(multi, true, "256_byte_valid_unicode");
	if (multi.size() != 256) ++failures;
    using SKEE::VR::KeyboardPolicy::ReadBufferedDraft;
    using SKEE::VR::KeyboardPolicy::BufferResult;
    std::string buffered = "initial", authoritative = "OCU";
    unsigned reads{};
    const auto reader = [&](char* output, std::uint32_t capacity) {
        ++reads;
        if (authoritative.size() + 1 > capacity) return capacity + 1;
        std::memcpy(output, authoritative.c_str(), authoritative.size() + 1);
        return static_cast<std::uint32_t>(authoritative.size());
    };
    const auto bufferCheck = [&](bool streamed, BufferResult expected, std::string_view text) {
        if (ReadBufferedDraft(streamed, buffered, reader) != expected || buffered != text)
            { ++failures; std::cerr << "FAIL buffered draft\n"; }
    };
    // No character events needed: each UI poll reflects the current full buffer.
    bufferCheck(false, BufferResult::Applied, "OCU");
    authoritative = "OCU edit"; bufferCheck(false, BufferResult::Applied, authoritative);
    authoritative = "OCU edi"; bufferCheck(false, BufferResult::Applied, authoritative);
    authoritative.clear(); bufferCheck(false, BufferResult::Applied, "");
    authoritative = "\xC3\xA9"; bufferCheck(false, BufferResult::Applied, authoritative);
    const auto beforeStreamed = reads;
    authoritative = "last-key"; bufferCheck(true, BufferResult::Skipped, "\xC3\xA9");
    if (reads != beforeStreamed) ++failures;
    authoritative.assign(256, 'a'); bufferCheck(false, BufferResult::TooLong, "\xC3\xA9");
    authoritative = "\xC3"; bufferCheck(false, BufferResult::Invalid, "\xC3\xA9");
    if (ReadBufferedDraft(false, buffered, [](char*, std::uint32_t) { return 0U; }) != BufferResult::TooLong || buffered != "\xC3\xA9") ++failures;
    using SKEE::VR::KeyboardPolicy::EditDraft;
    using SKEE::VR::KeyboardPolicy::EditResult;
    const auto edit = [&](std::string& draft, std::string_view input, EditResult expected, std::string_view text) {
        if (EditDraft(draft, input) != expected || draft != text) { ++failures; std::cerr << "FAIL draft edit\n"; }
    };
    std::string draft;
    edit(draft, "H", EditResult::Applied, "H");
    edit(draft, "ero", EditResult::Applied, "Hero");
    edit(draft, "\b", EditResult::Applied, "Her");
    edit(draft, "\xC3\xA9", EditResult::Applied, "Her\xC3\xA9");
    edit(draft, "\b", EditResult::Applied, "Her");
    edit(draft, "\xF0\x9F\x98\x80", EditResult::Applied, "Her\xF0\x9F\x98\x80");
    edit(draft, "\b", EditResult::Applied, "Her");
    edit(draft, "\x1b", EditResult::Cancel, "Her");
    edit(draft, "\xC3", EditResult::Invalid, "Her");
    edit(draft, "\n", EditResult::Invalid, "Her");
    edit(draft, std::string("ab\0cd",5), EditResult::Invalid, "Her");
    draft.clear(); edit(draft, "\b", EditResult::Applied, "");
    draft.assign(254, 'a');
    const auto limit = draft;
    edit(draft, "\xC3\xA9", EditResult::TooLong, limit);
    edit(draft, "b", EditResult::Applied, limit + "b");
    edit(draft, "c", EditResult::TooLong, limit + "b");
    edit(draft, "\bZ", EditResult::Applied, limit + "Z");

    using namespace SKEE::VR::KeyboardPolicy;
    if (KeyboardEventBelongs(1, 2, true) || KeyboardEventBelongs(0, 2, true) ||
        !KeyboardEventBelongs(2, 2, true) || !KeyboardEventBelongs(0, 2, false) ||
        KeyboardEventBelongs(1, 2, false)) {
        std::cerr << "FAIL keyboard event ownership\n";
        ++failures;
    }
    draft = "Prisoner";
    CompactInputState state;
    const auto compact = [&](std::string_view event,
        CompactEdit expected, std::string_view text, bool expectedEdited, std::size_t maxBytes = 255) {
        if (EditCompactDraft(draft, state, event, maxBytes) != expected ||
            draft != text || state.edited != expectedEdited) {
            std::cerr << "FAIL compact keyboard edit\n";
            ++failures;
        }
    };
    compact("\n", CompactEdit::Ignored, "Prisoner", false);
    const std::string_view repeatedPayloads[]{ "r", "r" };
    for (const auto payload : repeatedPayloads) {
        compact(payload, CompactEdit::Applied, state.edited ? "rr" : "r", true);
    }
    if (!state.CanAccept()) ++failures;
    compact("\x7F", CompactEdit::Applied, "r", true);
    compact("\xC3\xA9", CompactEdit::Applied, "r\xC3\xA9", true);
    compact("\b", CompactEdit::Applied, "r", true);
    compact("s", CompactEdit::TooLong, "r", true, 1);
    compact("\x1B", CompactEdit::Cancel, "r", true);
    draft = "Prisoner";
    state = {};
    compact("\b", CompactEdit::Applied, "Prisone", true);

    // Both events may see the last key when the UI drains a queued batch.
    // Distinct presses and genuine repeats both lack an event-specific edit.
    for (const std::string_view presses : { "rs", "rr" }) {
        draft = "Prisoner";
        state = {};
        authoritative = presses.back();
        for (const auto press : presses) {
            (void)press;
            const auto sample = ReadKeyBuffer(reader);
            if (!sample.valid || sample.bytes != 1) ++failures;
            compact({}, CompactEdit::PayloadMissing, "Prisoner", false);
        }
        compact("x", CompactEdit::Ignored, "Prisoner", false);
        if (state.CanAccept()) ++failures;
    }

    authoritative = "\xC3\xA9";
    const auto key = ReadKeyBuffer(reader);
    if (!key.valid || key.count != 2 || key.bytes != 2 || std::string_view(key.status) != "count_excludes_nul") ++failures;
    if (key.text != authoritative || std::string_view(ReadbackKind(key)) != "scalar") ++failures;
    const auto inclusive = ReadKeyBuffer([&](char* out, std::uint32_t cap) { return reader(out, cap) + 1; });
    if (!inclusive.valid || inclusive.count != 3 || inclusive.bytes != 2 ||
        std::string_view(inclusive.status) != "count_includes_nul") ++failures;
    const auto inconsistent = ReadKeyBuffer([&](char* out, std::uint32_t cap) { reader(out, cap); return 0U; });
    if (inconsistent.valid || inconsistent.bytes != 2 || std::string_view(inconsistent.status) != "count_mismatch") ++failures;
    const auto truncated = ReadKeyBuffer([&](char* out, std::uint32_t cap) { reader(out, cap); return cap + 1; });
    if (truncated.valid || std::string_view(truncated.status) != "count_mismatch") ++failures;
    if (ReadKeyBuffer([](char*, std::uint32_t) { return 0U; }).valid) ++failures;
    if (ReadKeyBuffer([](char*, std::uint32_t capacity) { return capacity + 1; }).valid) ++failures;
    authoritative.clear();
    const auto emptyKey = ReadKeyBuffer(reader);
    if (!emptyKey.valid || emptyKey.count != 0 || emptyKey.bytes != 0) ++failures;
    authoritative = "\xC3";
    if (ReadKeyBuffer(reader).valid) ++failures;

    authoritative = "\n";
    if (std::string_view(ReadbackKind(ReadKeyBuffer(reader))) != "separator") ++failures;
    authoritative = "Bjorn";
    if (std::string_view(ReadbackKind(ReadKeyBuffer(reader))) != "multiple_scalars") ++failures;
	if (failures) return 1;
	std::cout << "PASS: native VR keyboard UTF-8, buffered and compact input policy cases\n";
	return 0;
}
