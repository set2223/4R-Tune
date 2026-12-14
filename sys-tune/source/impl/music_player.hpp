#pragma once

#include "../tune_types.hpp"
namespace tune::hotkeys { enum class Action; }

namespace tune::impl {

    Result Initialize();
    void Exit();
    void Close();

    void TuneThreadFunc(void *);
    void GpioThreadFunc(void *);
    void PmdmntThreadFunc(void *);

    bool GetStatus();
    void Play();
    void Pause();
bool PauseForSleep();
void InterruptAudioWaitForSleep();
void WakeAfterSleep();
    void Next();
    void Prev();
    bool ApplyHotkey(hotkeys::Action action);

    float GetVolume();
    void SetVolume(float volume);
    float GetTitleVolume();
    void SetTitleVolume(float volume);
    float GetDefaultTitleVolume();
    void SetDefaultTitleVolume(float volume);

    RepeatMode GetRepeatMode();
    void SetRepeatMode(RepeatMode mode);
    ShuffleMode GetShuffleMode();
    void SetShuffleMode(ShuffleMode mode);

    u32 GetPlaylistSize();
    Result GetPlaylistItem(u32 index, char* buffer, size_t buffer_size);
    Result GetCurrentQueueItem(CurrentStats *out, char* buffer, size_t buffer_size);
    void ClearQueue();
    void MoveQueueItem(u32 src, u32 dst);
    void Select(u32 index);
    void Seek(u32 position);

    Result Enqueue(const char* buffer, size_t buffer_length, EnqueueType type);
    Result Remove(u32 index);

}
