#pragma once

#include "NapiHelper.h"

// sp.readFileInBackground(path, callback) (Thornswood #8344): reads a file on
// a worker thread and calls callback(text) with its whole text, or
// callback(undefined, error) when it could not be read, on a later tick.
// BackgroundFileReads.h says why this and not fs.readFile.
//
// The callback runs on tick, at the main menu and in the world alike, where
// no game function can be called: it is for keeping what was read, which the
// update handlers then act on.
namespace FileReadApi {

Napi::Value ReadFileInBackground(const Napi::CallbackInfo& info);

// Calls the callbacks of the reads finished since the last call. On every
// tick, from the JS thread.
void DeliverFinished(Napi::Env env);

inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("readFileInBackground",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(ReadFileInBackground)));
}

}
