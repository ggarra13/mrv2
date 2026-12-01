// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <pybind11/pybind11.h>

namespace py = pybind11;

// pybind11 types live in a namespace with hidden visibility on GCC/Clang.
// A class with default visibility that holds them as members triggers
// -Wattributes ("declared with greater visibility than the type of its
// field"), so we mark our class hidden too.  MSVC has no equivalent
// (and doesn't warn), so the macro is empty there.
#if defined(_WIN32) || defined(_MSC_VER)
#    define MRV2_PY_LOCAL
#else
#    define MRV2_PY_LOCAL __attribute__((visibility("hidden")))
#endif

namespace mrv
{

    //! Class used to redirect stdout and stderr to FLTK widget
    class MRV2_PY_LOCAL PyStdErrOutStreamRedirect
    {
        py::object _stdout;
        py::object _stderr;
        py::object _stdout_buffer;
        py::object _stderr_buffer;

        static bool interpreterAlive() noexcept
        {
            if (!Py_IsInitialized())
                return false;
#if PY_VERSION_HEX >= 0x030D0000
            return !Py_IsFinalizing();
#else
            return !_Py_IsFinalizing();
#endif
        }

    public:
        PyStdErrOutStreamRedirect()
        {
            // Safe whether or not the GIL is already held by this thread.
            py::gil_scoped_acquire gil;

            auto sysm = py::module_::import("sys");
            _stdout = sysm.attr("stdout");
            _stderr = sysm.attr("stderr");

            auto mrv2 = py::module_::import("mrv2");
            _stdout_buffer = mrv2.attr("FLTKRedirectOutput")();
            _stderr_buffer = mrv2.attr("FLTKRedirectError")();

            sysm.attr("stdout") = _stdout_buffer;
            sysm.attr("stderr") = _stderr_buffer;
        }

        ~PyStdErrOutStreamRedirect()
        {
            // If Python is shutting down, touching any py::object (even
            // just destroying it) is undefined behavior.  Leak the
            // references instead of crashing.
            if (!interpreterAlive())
            {
                _stdout.release();
                _stderr.release();
                _stdout_buffer.release();
                _stderr_buffer.release();
                return;
            }

            try
            {
                // The member destructors run after this body, so we must
                // hold the GIL here AND drop the references while we
                // still hold it.
                py::gil_scoped_acquire gil;

                auto sysm = py::module_::import("sys");
                sysm.attr("stdout") = _stdout;
                sysm.attr("stderr") = _stderr;

                _stdout = py::object();
                _stderr = py::object();
                _stdout_buffer = py::object();
                _stderr_buffer = py::object();
            }
            catch (...)
            {
                // Destructors must not throw (py::error_already_set, etc.)
                // Leak rather than decref without a GIL/valid state.
                _stdout.release();
                _stderr.release();
                _stdout_buffer.release();
                _stderr_buffer.release();
            }
        }

        PyStdErrOutStreamRedirect(const PyStdErrOutStreamRedirect&) = delete;
        PyStdErrOutStreamRedirect&
        operator=(const PyStdErrOutStreamRedirect&) = delete;
    };

} // namespace mrv
