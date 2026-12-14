#pragma once

enum {
    TuneGetResumeAfterSleep = 66, // No input, one inline byte (0 or 1).
    TuneSetResumeAfterSleep = 67, // One normal MapAlias input byte (0 or 1).
};
