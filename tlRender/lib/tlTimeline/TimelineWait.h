// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.
//
// Private helpers so that the timeline never blocks the browser's main thread.
//
// Two things block there and Emscripten forbids both: waiting on a future
// (pthread_cond_wait) and joining a thread (pthread_join, which is what a
// reader's destructor does). On the desktop, and on any thread but the browser's
// main one, these helpers do exactly what the plain code did before.

#pragma once

#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/threading.h>
#endif // __EMSCRIPTEN__

namespace tl
{
    namespace timeline
    {
#if defined(__EMSCRIPTEN__)
        namespace wait_detail
        {
            //! True while the main thread is suspended in waitFor(). Asyncify
            //! can only have one suspended stack, so a nested wait (an event
            //! that runs while we are sleeping) falls back to a plain get().
            //! Only touched on the main thread.
            inline bool& sleeping()
            {
                static bool out = false;
                return out;
            }
        }
#endif // __EMSCRIPTEN__

        //! Wait for a future and get its value.
        //!
        //! On the browser's main thread this polls and hands control back to
        //! the browser between polls (emscripten_sleep, so -sASYNCIFY is
        //! required), so the page stays alive and the worker that fulfils the
        //! future can run. Elsewhere it is just get().
        template <typename T>
        T waitFor(std::future<T>& future)
        {
#if defined(__EMSCRIPTEN__)
            if (future.valid() &&
                emscripten_is_main_browser_thread() &&
                !wait_detail::sleeping())
            {
                struct Guard
                {
                    Guard() { wait_detail::sleeping() = true; }
                    ~Guard() { wait_detail::sleeping() = false; }
                } guard;
                // Ready, or deferred (runs inside get(), nothing to wait for).
                while (std::future_status::timeout ==
                       future.wait_for(std::chrono::seconds(0)))
                {
                    emscripten_sleep(1);
                }
            }
#endif // __EMSCRIPTEN__
            return future.get();
        }

        //! Wait for a temporary future.
        template <typename T>
        T waitFor(std::future<T>&& future)
        {
            return waitFor(future);
        }

        //! Let go of a reader. A reader's destructor joins its thread, so on the
        //! browser's main thread the last reference is dropped on a detached
        //! thread instead. Elsewhere it is reset() in place, as before.
        template <typename P>
        void releaseReader(P& reader)
        {
#if defined(__EMSCRIPTEN__)
            if (reader && emscripten_is_main_browser_thread())
            {
                std::thread([r = std::move(reader)]() mutable
                            {
                                r.reset();
                            }).detach();
                return;
            }
#endif // __EMSCRIPTEN__
            reader.reset();
        }

        //! Let go of several readers; see releaseReader().
        template <typename P>
        void releaseReaders(std::vector<P>& readers)
        {
#if defined(__EMSCRIPTEN__)
            if (!readers.empty() && emscripten_is_main_browser_thread())
            {
                std::thread([r = std::move(readers)]() mutable
                            {
                                r.clear();
                            }).detach();
                readers.clear();
                return;
            }
#endif // __EMSCRIPTEN__
            readers.clear();
        }
    }
}
