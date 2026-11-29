/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

// Use after a borrowing parameter or after the qualifiers of a borrowing member function.
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::lifetimebound)
#define CHELPER_LIFETIME_BOUND [[clang::lifetimebound]]
#elif __has_cpp_attribute(msvc::lifetimebound)
#define CHELPER_LIFETIME_BOUND [[msvc::lifetimebound]]
#endif
#if __has_cpp_attribute(gsl::Pointer)
#define CHELPER_LIFETIME_POINTER [[gsl::Pointer]]
#endif
#endif

#ifndef CHELPER_LIFETIME_BOUND
#define CHELPER_LIFETIME_BOUND
#endif

// For copyable handles that borrow their pointee without owning it.
#ifndef CHELPER_LIFETIME_POINTER
#define CHELPER_LIFETIME_POINTER
#endif
