#pragma once

#include "editor_info.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/auth/user_auth.hpp"
#include "maicord/ui/account/login_view.hpp"
#include "maicord/ui/text/secure_edit.hpp"

namespace maicord::app_detail {

// A field and its virtual id under the Editor view (AutofillId(editor, id)): the sign-in name (an e-mail address or a
// phone number), the password, and the code of the multi-factor step.
enum class AutofillField : u8 { none, name, password, code, count };

inline constexpr u8 autofill_bit(AutofillField field) noexcept {
    return static_cast<u8>(1u << static_cast<u8>(field));
}

// The fields that the page shows, as autofill_bit flags: the name and the password on the sign-in form, and the code
// on the multi-factor step of an authenticator app or a text message (a backup code or a security key has no value to
// fill). No fields while the page is hidden, while it waits (the sign-in is sent, the session is restored) and in its
// other modes (browser, phone verification, recovery, password reset, the security key's PIN).
inline u8 autofill_fields(bool shown, LoginStatus status, LoginRemoteStatus remote, bool reset_mode,
                          UserAuthMfaType mfa) noexcept {
    if (!shown || reset_mode) return 0;
    if (status == LoginStatus::mfa_required || status == LoginStatus::mfa_input_invalid ||
        status == LoginStatus::mfa_code_rejected)
        return mfa == UserAuthMfaType::totp || mfa == UserAuthMfaType::sms ? autofill_bit(AutofillField::code) : 0;
    const bool waiting = status == LoginStatus::submitting || status == LoginStatus::restoring_session ||
                         status == LoginStatus::mfa_backup_acknowledgement ||
                         status == LoginStatus::webauthn_required || status == LoginStatus::webauthn_failed;
    return waiting || login_credential_fields_hidden(status, remote, false) || login_requires_back(status, remote)
               ? 0
               : static_cast<u8>(autofill_bit(AutofillField::name) | autofill_bit(AutofillField::password));
}

// The hints (ViewStructure.setAutofillHints) and the input type of a field: View.AUTOFILL_HINT_USERNAME and
// AUTOFILL_HINT_EMAIL_ADDRESS, AUTOFILL_HINT_PASSWORD, and AndroidX HintConstants' AUTOFILL_HINT_SMS_OTP or
// AUTOFILL_HINT_2FA_APP_OTP by the code's method. The input types are those of the fields' EditorInfo.
struct AutofillFieldInfo {
    const char* hints[2];
    i32 input_type;
};

inline AutofillFieldInfo autofill_field_info(AutofillField field, UserAuthMfaType mfa) noexcept {
    return field == AutofillField::name
               ? AutofillFieldInfo{{"username", "emailAddress"}, ime_editor_info(ImeField::email).input_type}
           : field == AutofillField::password
               ? AutofillFieldInfo{{"password", nullptr}, ime_editor_info(ImeField::password).input_type}
               : AutofillFieldInfo{{mfa == UserAuthMfaType::sms ? "smsOTPCode" : "2faAppOTPCode", nullptr},
                                   ime_editor_info(ImeField::number).input_type};
}

// A value that the password manager fills in replaces the field's text, with the caret at its end. The name then shows
// its text (it was masked while it held a pasted sign-in link; the client masks a new link again). False when the
// value does not fit or is not valid text: the field keeps its text.
inline bool autofill_fill(SecureEdit* edit, AutofillField field, ConstSlice<u16> value) noexcept {
    u32 units = 0;
    SecureEditUtf16Change change{};
    if (secure_edit_utf16_length(*edit, &units) != SecureEditResult::unchanged ||
        secure_edit_replace_utf16(edit, 0, units, value, &change) != SecureEditResult::changed)
        return false;
    if (field == AutofillField::name) edit->password = false;
    return true;
}

// What the framework has heard: each field's text revision, the field it has as focused, whether it has a session for
// the page (a field was entered), and whether the form was sent and not refused (the form did not come back).
struct AutofillTracker {
    u32 revisions[static_cast<u32>(AutofillField::count)];
    AutofillField entered;
    bool started, submitted;
};

// What to tell the framework after a turn, in this order: notifyViewExited, notifyViewEntered, notifyValueChanged,
// then commit (it offers to save what the user signed in with) or cancel.
struct AutofillStep {
    AutofillField exited, entered, changed;
    bool commit, cancel;
};

// One turn: the fields that the page shows, the field with the text focus, each field's text revision, the page's
// status and whether the page is up. Only the focused field's own changes are told (the framework knows a value that
// it filled in, and the client clears the password when it sends the form). The session ends when the page goes (the
// account starts) or the account starts behind it (restoring the session): it commits after a sign-in that the form
// sent and that was not refused, and cancels after any other way in (a QR code, the browser) or none.
inline AutofillStep autofill_step(AutofillTracker* tracker, u8 fields, AutofillField focus, const u32* revisions,
                                  LoginStatus status, bool page) noexcept {
    AutofillStep step{};
    if (!(fields & autofill_bit(focus))) focus = AutofillField::none;
    if (focus != tracker->entered) {
        step.exited = tracker->entered;
        step.entered = focus;
        tracker->entered = focus;
        tracker->started = tracker->started || focus != AutofillField::none;
    }
    const u32 index = static_cast<u32>(focus);
    if (focus != AutofillField::none && revisions[index] != tracker->revisions[index]) step.changed = focus;
    copy_bytes(tracker->revisions, revisions, sizeof(tracker->revisions));
    // A refused sign-in brings the form back; the multi-factor step keeps the sign-in it continues.
    tracker->submitted = status == LoginStatus::submitting ||
                         (tracker->submitted && !(fields & autofill_bit(AutofillField::password)));
    if (tracker->started && (status == LoginStatus::restoring_session || !page)) {
        step.commit = tracker->submitted;
        step.cancel = !step.commit;
        tracker->started = tracker->submitted = false;
    }
    return step;
}

}
