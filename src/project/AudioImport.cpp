#include "AudioImport.h"
#include "core/ChildProcess.h"

#include "ProjectFiles.h"
#include "dsp/sampler/SampleStorage.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

namespace spinus::project
{

namespace
{
constexpr const char* engineFormats = "wav;aif;aiff;flac";

/** With `tolerant`, a file that stops decoding part way (some MP3s do) keeps what was read. */
juce::Result decodeWithSpinus (const juce::File& source, const juce::File& flac, bool tolerant)
{
    std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (source));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return juce::Result::fail ("Spinus cannot read " + source.getFileName());

    juce::FlacAudioFormat format;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (flac);
    auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                      .withSampleRate (reader->sampleRate)
                                                      .withNumChannels ((int)juce::jmin (2u, reader->numChannels))
                                                      .withBitsPerSample (24));
    if (writer == nullptr)
        return juce::Result::fail ("cannot write " + flac.getFullPathName());
    constexpr int block = 65536;
    juce::AudioBuffer<float> buffer ((int)juce::jmin (2u, reader->numChannels), block);
    for (juce::int64 at = 0; at < reader->lengthInSamples; at += block)
    {
        const auto n = (int)juce::jmin<juce::int64> (block, reader->lengthInSamples - at);
        if (! reader->read (&buffer, 0, n, at, true, buffer.getNumChannels() > 1))
        {
            if (tolerant && at > 0)
                break;
            return juce::Result::fail ("Spinus cannot read all of " + source.getFileName());
        }
        if (! writer->writeFromAudioSampleBuffer (buffer, 0, n))
            return juce::Result::fail ("cannot write " + flac.getFullPathName());
    }
    return juce::Result::ok();
}

juce::Result decodeWithFfmpeg (const juce::File& source, const juce::File& flac)
{
    core::ChildProcess ffmpeg;
    if (! ffmpeg.start (juce::StringArray { "ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-i",
                                            source.getFullPathName(), "-vn", "-c:a", "flac", "-sample_fmt", "s32", "-f",
                                            "flac", flac.getFullPathName() },
                        core::ChildProcess::wantStdErr))
        return juce::Result::fail ("Spinus cannot read " + source.getFileName() + " by itself. " + installFfmpeg +
                                   " to use it.");
    const auto output = ffmpeg.readAllProcessOutput();
    ffmpeg.waitForProcessToFinish (-1);
    if (ffmpeg.getExitCode() != 0 || ! flac.existsAsFile())
        return juce::Result::fail ("Spinus cannot read " + source.getFileName() + ": " +
                                   output.trim().upToFirstOccurrenceOf ("\n", false, false));
    return juce::Result::ok();
}
} // namespace

bool isImportableAudio (const juce::File& file)
{
    return file.hasFileExtension (ownAudioFormats) || file.hasFileExtension (ffmpegAudioFormats);
}

juce::File getDecodedAudioFolder()
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("spinus-decoded-audio");
}

namespace
{
juce::File markerFor (const juce::File& file) { return file.getSiblingFile ("." + file.getFileName() + ".decoded"); }

std::unique_ptr<juce::TemporaryFile> stage (const juce::File& target, const juce::File& projectFolder)
{
    // Save As copies audio/ recursively. Keep unfinished imports outside it on the same volume.
    const auto parent = projectFolder == juce::File() ? target.getParentDirectory() : projectFolder;
    return std::make_unique<juce::TemporaryFile> (
        target, parent.getChildFile (".spinus-import-" + juce::Uuid().toString() + target.getFileExtension()));
}

juce::Result preparePlayable (const juce::File& source, const juce::File& folder, juce::File& playable,
                              std::unique_ptr<juce::TemporaryFile>& staged, juce::String& marker,
                              const juce::File& projectFolder = {})
{
    if (! source.existsAsFile())
        return juce::Result::fail (source.getFullPathName() + " does not exist");
    if (source.hasFileExtension (engineFormats))
    {
        playable = source;
        return juce::Result::ok();
    }
    if (! folder.createDirectory())
        return juce::Result::fail ("cannot create " + folder.getFullPathName());

    // Two takes can have the same name, size and timestamp. Keep a marker per decoded file, including
    // numbered siblings. Check the output too in case a different FLAC has since replaced it.
    juce::FileInputStream input (source);
    if (! input.openedOk())
        return juce::Result::fail ("Spinus cannot read " + source.getFullPathName());
    const auto hash = juce::SHA256 (input).toHexString();
    if (input.getStatus().failed() || input.getPosition() != input.getTotalLength())
        return juce::Result::fail ("Spinus cannot read all of " + source.getFullPathName());

    const auto name = source.getFileNameWithoutExtension();
    auto target = folder.getChildFile (name + ".flac");
    for (int n = 2; target.exists(); ++n)
    {
        const auto stamp = markerFor (target).loadFileAsString();
        if (stamp.startsWith (hash + " ") && target.existsAsFile() &&
            stamp == hash + " " + juce::SHA256 (target).toHexString())
        {
            playable = std::move (target);
            return juce::Result::ok();
        }
        target = folder.getChildFile (name + "(" + juce::String (n) + ").flac");
    }

    staged = stage (target, projectFolder);
    const auto& partial = staged->getFile();
    // Spinus's own decoder first; ffmpeg for what it cannot read (all of); and as a last resort, as much
    // as Spinus could read.
    auto result = juce::Result::fail ({});
    if (source.hasFileExtension (ownAudioFormats))
        result = decodeWithSpinus (source, partial, false);
    if (result.failed())
    {
        result = decodeWithFfmpeg (source, partial);
        if (result.failed() && source.hasFileExtension (ownAudioFormats))
        {
            partial.deleteFile(); // FileOutputStream appends to existing files
            result = decodeWithSpinus (source, partial, true);
        }
    }
    if (result.failed())
        return result;
    marker = hash + " " + juce::SHA256 (partial).toHexString();
    playable = std::move (target);
    return juce::Result::ok();
}

juce::Result publish (const juce::TemporaryFile& staged, const juce::String& marker)
{
    const auto& target = staged.getTargetFile();
    if (target.exists() || target.isSymbolicLink() || ! staged.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Spinus could not put the imported audio at " + target.getFullPathName());
    if (marker.isNotEmpty())
        markerFor (target).replaceWithText (marker);
    return juce::Result::ok();
}
} // namespace

juce::Result makePlayable (const juce::File& source, const juce::File& folder, juce::File& playable)
{
    std::unique_ptr<juce::TemporaryFile> staged;
    juce::String marker;
    auto result = preparePlayable (source, folder, playable, staged, marker);
    return result.wasOk() && staged ? publish (*staged, marker) : result;
}

juce::Result PendingAudio::prepare (const juce::File& source, const juce::File& projectFolder)
{
    if (! isImportableAudio (source))
        return juce::Result::fail ("Unsupported audio file " + source.getFileName());
    folder = projectFolder;
    const auto audio = folder == juce::File() ? getDecodedAudioFolder() : folder.getChildFile ("audio");
    if (auto result = preparePlayable (source, audio, target, staged, marker, folder); result.failed())
        return result;

    if (folder != juce::File() && ! target.isAChildOf (audio))
    {
        if (auto result = audio.createDirectory(); result.failed())
            return result;
        target = audio.getChildFile (source.getFileName());
        if (! target.existsAsFile() || ! target.hasIdenticalContentTo (source))
        {
            if (target.exists())
                target = target.getNonexistentSibling (true);
            staged = stage (target, projectFolder);
            if (! source.copyFileTo (staged->getFile()))
                return juce::Result::fail ("Spinus could not copy " + source.getFileName() +
                                           describeWriteProblem (target));
        }
    }

    const auto& file = staged ? staged->getFile() : target;
    std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return juce::Result::fail ("Spinus cannot read " + source.getFileName() + " as audio.");
    seconds = (double)reader->lengthInSamples / reader->sampleRate;
    modified = file.getLastModificationTime();
    size = file.getSize();
    return juce::Result::ok();
}

juce::Result PendingAudio::finish (juce::String& path)
{
    if (staged)
    {
        if (auto result = publish (*staged, marker); result.failed())
            return result;
    }
    else if (! target.existsAsFile() || target.getLastModificationTime() != modified || target.getSize() != size)
        return juce::Result::fail (target.getFileName() + " changed during import. Try again.");
    path = folder == juce::File() ? target.getFullPathName()
                                  : target.getRelativePathFrom (folder.getChildFile ("audio"))
                                        .replaceCharacter (juce::File::getSeparatorChar(), '/');
    return juce::Result::ok();
}

juce::Result importAudio (const juce::File& source, const juce::File& projectFolder, juce::String& path)
{
    if (projectFolder == juce::File())
    {
        juce::File playable;
        auto result = makePlayable (source, getDecodedAudioFolder(), playable);
        if (result.wasOk())
            path = playable.getFullPathName();
        return result;
    }

    // Decoded straight into the project's audio/ folder; files that play as they are get copied in.
    const auto audio = projectFolder.getChildFile ("audio");
    juce::File playable;
    if (auto result = makePlayable (source, audio, playable); result.failed())
        return result;
    if (playable.isAChildOf (audio))
    {
        path = playable.getRelativePathFrom (audio).replaceCharacter (juce::File::getSeparatorChar(), '/');
        return juce::Result::ok();
    }
    return importAudioFile (projectFolder, playable, path);
}

} // namespace spinus::project
