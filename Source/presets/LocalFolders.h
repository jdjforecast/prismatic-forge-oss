#pragma once

// Folder names on disk that older installs and the developer's measurement setup already use. They are file-system
// paths only and are never shown in the UI. Kept in this one file so the public export (tools/export_public.sh)
// can set them to generic names without touching the code that reads them.
namespace vf::localfolders
{
    // Presets/Imported/<kLegacyPreviews>: where "Import previews" wrote before EXP-31m. Still read so an old install's
    // imports keep their place in the browser (shown under Imported/<presets::kPreviewsFolder>) and aren't imported
    // twice. Empty = no such folder.
    inline constexpr const char* kLegacyPreviews = "";

    // ~/Music/VibeForge/References/<kReferenceLibrary>: the reference library the SQ harness measures against
    // (renders of the reference clip, listed in its manifest.json). Never shipped, never in the repo.
    inline constexpr const char* kReferenceLibrary = "Library";
}
