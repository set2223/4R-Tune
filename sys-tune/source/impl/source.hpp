#pragma once

#include <switch.h>
#include <array>
#include <memory>
#include "../dsee/dsee_stream.h"
#include "resamplers/SDL_audioEX.h"

enum class SourceType {
    NONE,
    MP3,
    FLAC,
    WAV,
};

class Source {
  private:
    FsFile m_file = {};
    s64 m_offset = 0;
    s64 m_size = 0;

  protected:
    // SOURCE: https://dev.krzaq.cc/post/you-dont-need-a-stateful-deleter-in-your-unique_ptr-usually/
    // used for deconstructor for smart pointers.
    template<auto func>
    struct FunctionCaller {
        template<typename... Us>
        auto operator()(Us&&... us) const {
            return func(std::forward<Us...>(us...));
        }
    };
    template<auto func>
    using Deleter = FunctionCaller<func>;

    template<size_t Size>
    struct BufferedFileData {
        u8 data[Size];
        s64 off;
        s64 size;
  };

  protected:
    // increasing the size of this buffer also increases the memory used by the resampler.
    static inline std::array<s16, 1024 * 4> m_resample_buffer;
    // increasing this reduces io calls.
    static inline BufferedFileData<1024 * 64> m_buffered;
  private:
    using UniqueAudioStream = std::unique_ptr<SDL_AudioStream, Deleter<&SDL_FreeAudioStreamEX>>;
    UniqueAudioStream m_sdl_stream{nullptr};
    bool m_native_stream{};
    bool m_decode_eof{};

  public:
    Source(FsFile &&file);
    virtual ~Source();

    bool SetupResampler(int output_channels, int output_sample_rate);
    s64 Resample(u8* out, std::size_t size);
    bool SeekTo(u32 target);

    size_t ReadFile(void *buffer, size_t read_size);
    s64 TellFile();
    bool SeekFile(s64 offset, int origin);

    virtual bool IsOpen() = 0;
    virtual size_t Decode(size_t sample_count, s16 *data) = 0;
    virtual std::pair<u64, u64> Tell() = 0;
    virtual bool Seek(u64 target) = 0;

    virtual int GetSampleRate() = 0;
    virtual int GetChannelCount() = 0;
    virtual DseeInput GetDseeInput() = 0;
};

std::unique_ptr<Source> OpenFile(const char *path);
SourceType GetSourceType(const char* path);
