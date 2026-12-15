#include "../../src/app/android/autofill.hpp"
#include "../support/test_check.hpp"

// Autofill on Android's sign-in page (src/app/android/autofill.hpp): the fields that the page gives a password manager
// and their hints, a value that the manager fills in, and what the framework is told as the focus, the text and the
// page change. The framework offers to save a sign-in only after a commit, so a commit comes only after a sign-in that
// the form sent and that was not refused.

namespace maicord {
namespace {

using namespace app_detail;

bool holds(const SecureEdit& edit, const char* text) noexcept {
    u32 bytes = 0;
    while (text[bytes]) ++bytes;
    return edit.storage.bytes == bytes && bytes_equal(edit.storage.data, text, bytes);
}

constexpr u8 kName = autofill_bit(AutofillField::name), kPassword = autofill_bit(AutofillField::password),
             kCode = autofill_bit(AutofillField::code), kForm = kName | kPassword;

u8 fields(LoginStatus status, UserAuthMfaType mfa = UserAuthMfaType::totp, bool shown = true,
          bool reset_mode = false) noexcept {
    return autofill_fields(shown, status, LoginRemoteStatus::idle, reset_mode, mfa);
}

void field_mapping() noexcept {
    check(fields(LoginStatus::idle) == kForm && fields(LoginStatus::rejected) == kForm &&
              fields(LoginStatus::session_expired) == kForm && fields(LoginStatus::signed_out) == kForm,
          "the sign-in form gives the name and the password");
    check(fields(LoginStatus::idle, UserAuthMfaType::totp, false) == 0, "a hidden page gives no field");
    check(fields(LoginStatus::idle, UserAuthMfaType::totp, true, true) == 0, "the password reset gives no field");
    check(fields(LoginStatus::submitting) == 0 && fields(LoginStatus::restoring_session) == 0,
          "a page that waits gives no field");
    check(fields(LoginStatus::mfa_required, UserAuthMfaType::totp) == kCode &&
              fields(LoginStatus::mfa_code_rejected, UserAuthMfaType::sms) == kCode &&
              fields(LoginStatus::mfa_input_invalid, UserAuthMfaType::sms) == kCode,
          "the multi-factor step gives the code of an app or a text message");
    check(fields(LoginStatus::mfa_required, UserAuthMfaType::backup) == 0 &&
              fields(LoginStatus::mfa_required, UserAuthMfaType::webauthn) == 0 &&
              fields(LoginStatus::mfa_backup_acknowledgement) == 0 && fields(LoginStatus::webauthn_required) == 0,
          "a backup code and a security key give no field");
    check(fields(LoginStatus::browser_waiting) == 0 && fields(LoginStatus::recovery_editing) == 0 &&
              fields(LoginStatus::recovery_phone_required) == 0 && fields(LoginStatus::captcha_required) == 0,
          "the browser, recovery, phone verification and CAPTCHA modes give no field");

    const AutofillFieldInfo name = autofill_field_info(AutofillField::name, UserAuthMfaType::totp);
    const AutofillFieldInfo password = autofill_field_info(AutofillField::password, UserAuthMfaType::totp);
    check(c_string_equal(name.hints[0], "username") && c_string_equal(name.hints[1], "emailAddress") &&
              name.input_type == (0x1 | 0x20),
          "the name: username and e-mail address hints, an e-mail address input");
    check(c_string_equal(password.hints[0], "password") && !password.hints[1] && password.input_type == (0x1 | 0x80),
          "the password: the password hint and a password input");
    const AutofillFieldInfo sms = autofill_field_info(AutofillField::code, UserAuthMfaType::sms);
    const AutofillFieldInfo app = autofill_field_info(AutofillField::code, UserAuthMfaType::totp);
    check(c_string_equal(sms.hints[0], "smsOTPCode") && c_string_equal(app.hints[0], "2faAppOTPCode") &&
              !sms.hints[1] && sms.input_type == 0x2 && app.input_type == 0x2,
          "the code: a text message's or an authenticator app's one-time code, a number input");
}

void fill_values() noexcept {
    SecureEdit name{}, password{};
    if (!secure_edit_initialize(&name, 32, false) || !secure_edit_initialize(&password, 16, true)) {
        check(false, "fields initialized");
        return;
    }
    secure_edit_assign(&name, {"https://link", 12});
    name.password = true; // a pasted sign-in link is masked
    const u32 revision = name.revision;
    const u16 address[] = {u'a', u'@', u'b', u'.', u'c', 0x00E9};
    check(autofill_fill(&name, AutofillField::name, {address, 6}) && holds(name, "a@b.c\xC3\xA9") &&
              name.caret == 7 && name.anchor == 7 && name.revision != revision && !name.password,
          "a filled name replaces the text, shows it and puts the caret at its end");
    const u16 secret[] = {u's', u'3', u'c', u'r', u'e', u't'};
    check(autofill_fill(&password, AutofillField::password, {secret, 6}) && holds(password, "s3cret") &&
              password.password,
          "a filled password replaces the text and stays masked");
    u16 long_value[17];
    for (u16& unit : long_value) unit = u'x';
    check(!autofill_fill(&password, AutofillField::password, {long_value, 17}) && holds(password, "s3cret"),
          "a value that does not fit leaves the field's text");
    const u16 broken[] = {u'a', 0xD800};
    check(!autofill_fill(&name, AutofillField::name, {broken, 2}) && holds(name, "a@b.c\xC3\xA9"),
          "a value that is not valid text leaves the field's text");
    const u16 empty[] = {0};
    check(autofill_fill(&name, AutofillField::name, {empty, 0}) && name.storage.bytes == 0,
          "an empty value clears the field");
    secure_edit_release(&password);
    secure_edit_release(&name);
}

struct Turn {
    AutofillTracker tracker{};
    u32 revisions[4]{};

    AutofillStep operator()(u8 shown, AutofillField focus, LoginStatus status, bool page = true) noexcept {
        return autofill_step(&tracker, shown, focus, revisions, status, page);
    }
};

bool quiet(const AutofillStep& step) noexcept {
    return step.exited == AutofillField::none && step.entered == AutofillField::none &&
           step.changed == AutofillField::none && !step.commit && !step.cancel;
}

void sign_in_commits() noexcept {
    Turn turn;
    AutofillStep step = turn(kForm, AutofillField::name, LoginStatus::idle);
    check(step.entered == AutofillField::name && step.exited == AutofillField::none && turn.tracker.started,
          "the focused name is entered and starts the session");
    ++turn.revisions[1];
    step = turn(kForm, AutofillField::name, LoginStatus::idle);
    check(step.changed == AutofillField::name && step.entered == AutofillField::none, "typing in the name is told");
    check(quiet(turn(kForm, AutofillField::name, LoginStatus::idle)), "a turn without a change tells nothing");
    ++turn.revisions[2];
    step = turn(kForm, AutofillField::password, LoginStatus::idle);
    check(step.exited == AutofillField::name && step.entered == AutofillField::password &&
              step.changed == AutofillField::password,
          "the focus moves to the password, and its text typed in the same turn is told");
    ++turn.revisions[1];
    check(quiet(turn(kForm, AutofillField::password, LoginStatus::idle)),
          "a fill of the field without the focus is not told back");
    ++turn.revisions[2];
    step = turn(0, AutofillField::none, LoginStatus::submitting);
    check(step.exited == AutofillField::password && step.changed == AutofillField::none && !step.commit &&
              !step.cancel,
          "sending the form leaves the password and does not tell its cleared text");
    step = turn(0, AutofillField::none, LoginStatus::restoring_session);
    check(step.commit && !step.cancel && !turn.tracker.started, "the account starts after the sign-in: commit");
    check(quiet(turn(0, AutofillField::none, LoginStatus::restoring_session)) &&
              quiet(turn(0, AutofillField::none, LoginStatus::idle, false)),
          "the ended session tells nothing more");
}

void multi_factor_commits() noexcept {
    Turn turn;
    turn(kForm, AutofillField::password, LoginStatus::idle);
    turn(0, AutofillField::none, LoginStatus::submitting);
    AutofillStep step = turn(kCode, AutofillField::code, LoginStatus::mfa_required);
    check(step.entered == AutofillField::code, "the code field of the multi-factor step is entered");
    ++turn.revisions[3];
    check(turn(kCode, AutofillField::code, LoginStatus::mfa_required).changed == AutofillField::code,
          "typing the code is told");
    turn(0, AutofillField::none, LoginStatus::submitting);
    step = turn(0, AutofillField::none, LoginStatus::restoring_session);
    check(step.commit && !step.cancel, "the account starts after the code: commit");
}

void refused_sign_in_does_not_commit() noexcept {
    Turn turn;
    turn(kForm, AutofillField::password, LoginStatus::idle);
    turn(0, AutofillField::none, LoginStatus::submitting);
    AutofillStep step = turn(kForm, AutofillField::password, LoginStatus::rejected);
    check(step.entered == AutofillField::password && !step.commit && !step.cancel && turn.tracker.started,
          "a refused sign-in brings the form back and keeps the session");
    // Then the user signs in another way (a QR code): the account starts with no sign-in from the form.
    step = turn(0, AutofillField::none, LoginStatus::restoring_session);
    check(!step.commit && step.cancel, "a refused sign-in followed by another way in cancels");

    Turn shell;
    shell(kForm, AutofillField::password, LoginStatus::idle);
    shell(0, AutofillField::none, LoginStatus::submitting);
    step = shell(0, AutofillField::none, LoginStatus::idle, false);
    check(step.commit && !step.cancel, "the page that goes right after a sent sign-in (a saved shell) commits");

    Turn away;
    away(kForm, AutofillField::name, LoginStatus::idle);
    step = away(0, AutofillField::none, LoginStatus::idle, false);
    check(step.cancel && !step.commit, "a page that goes without a sign-in cancels");

    Turn restore;
    check(quiet(restore(0, AutofillField::none, LoginStatus::restoring_session)),
          "a saved session that starts without a field entered tells nothing");
    check(quiet(restore(kForm, AutofillField::none, LoginStatus::idle)) && !restore.tracker.started,
          "a form without a focused field starts no session");
    check(restore(kName, AutofillField::password, LoginStatus::idle).entered == AutofillField::none,
          "a focused field that the page does not give is not entered");
}

void run() noexcept {
    field_mapping();
    fill_values();
    sign_in_commits();
    multi_factor_commits();
    refused_sign_in_does_not_commit();
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_android_autofill_entry) {
    maicord::run();
    maicord::test_exit(maicord::g_failures, "android autofill");
}
