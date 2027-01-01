#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

namespace claw::frontend {

// One use of a dated API, gated against the edition this unit's
// package targets (compatibility decision 2027-01-01):
//
// - `@since` newer than the edition's language version (or a
//   newer edition) is an error: the API does not exist for this
//   project yet, and the tutor names the edition to raise to.
// - At or after `removed_in`, the API is gone for this edition:
//   an error naming the removal version and the replacement.
// - Otherwise a deprecated API warns, naming the replacement
//   and the removal version when declared. The warning stays a
//   warning in every profile (the driver exempts CAT0118 from
//   release promotion): the one-release migration window is
//   the point of the policy.
//
// Removal wins over since (an API both introduced and removed
// relative to a far-future edition is simply gone), and each
// source line reports a given API once even when the line names
// it in two positions or a type node resolves twice.
void SemanticAnalyzer::checkCompatUse(
    const SourceSpan& span, const std::string& displayName,
    const compat::CompatMetadata& metadata) {
    if (metadata.empty() || compatSuppressionDepth > 0) {
        return;
    }
    const auto reportOnce = [&](const char* code, bool isWarning,
                                const std::string& message) {
        const std::string key = std::to_string(span.line) + ":" +
                                displayName + ":" + code;
        if (!compatReportedUses.insert(key).second) {
            return;
        }
        if (isWarning) {
            reportWarning(span, message, code);
        } else {
            reportError(span, message, code);
        }
    };

    if (metadata.removedIn &&
        compatLanguageVersion >= *metadata.removedIn) {
        std::string message = "'" + displayName +
                              "' was deprecated";
        if (metadata.deprecatedSince) {
            message += " in " + metadata.deprecatedSince->str();
        }
        message += " and removed in " + metadata.removedIn->str() +
                   "; this project targets edition \"" +
                   compatEdition + "\" (language version " +
                   compatLanguageVersion.str() +
                   "), so the API no longer exists here. Hint: ";
        message += metadata.replacement.empty()
                       ? "migrate this use to the replacement the "
                         "deprecation pointed at."
                       : "use '" + metadata.replacement +
                             "' instead.";
        if (!metadata.deprecatedDescription.empty()) {
            message += " " + metadata.deprecatedDescription;
        }
        reportOnce("CAT0121", false, message);
        return;
    }

    const bool sinceTooNew =
        (metadata.sinceVersion &&
         *metadata.sinceVersion > compatLanguageVersion) ||
        (!metadata.sinceEdition.empty() &&
         metadata.sinceEdition > compatEdition);
    if (sinceTooNew) {
        std::string message = "'" + displayName + "' is not available";
        if (metadata.sinceVersion) {
            message += " until version " +
                       metadata.sinceVersion->str();
        }
        if (!metadata.sinceEdition.empty()) {
            message += metadata.sinceVersion ? " (edition \"" : " until edition \"";
            message += metadata.sinceEdition + "\"";
            message += metadata.sinceVersion ? ")" : "";
        }
        message += "; this project targets edition \"" +
                   compatEdition + "\" (language version " +
                   compatLanguageVersion.str() +
                   "). Hint: raise `edition` in claw.toml";
        if (!metadata.sinceEdition.empty()) {
            message += " to \"" + metadata.sinceEdition + "\"";
        }
        message += ", or use an API available in edition \"" +
                   compatEdition + "\".";
        if (!metadata.sinceDescription.empty()) {
            message += " " + metadata.sinceDescription;
        }
        reportOnce("CAT0120", false, message);
        return;
    }

    if (metadata.deprecated) {
        std::string message = "'" + displayName + "' is deprecated";
        if (metadata.deprecatedSince) {
            message += " since " + metadata.deprecatedSince->str();
        }
        if (metadata.removedIn) {
            message += " and will be removed in " +
                       metadata.removedIn->str();
        }
        message += ". Hint: ";
        message += metadata.replacement.empty()
                       ? "move this use to the replacement the "
                         "deprecation points at, or keep it only "
                         "while migrating."
                       : "use '" + metadata.replacement +
                             "' instead, or keep this use only "
                             "while migrating.";
        if (!metadata.deprecatedDescription.empty()) {
            message += " " + metadata.deprecatedDescription;
        }
        reportOnce("CAT0118", true, message);
    }
}

} // namespace claw::frontend
