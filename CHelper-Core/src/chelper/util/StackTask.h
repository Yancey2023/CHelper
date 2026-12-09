/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <coroutine>
#include <exception>
#include <optional>
#include <utility>
#include <variant>

namespace CHelper {

    struct StackTaskFrame {
        std::coroutine_handle<> handle;
        StackTaskFrame *parent = nullptr;
        StackTaskFrame **top = nullptr;
    };

    // The driver resumes one frame at a time. Suspending a parent never calls
    // resume() on its child, so the machine stack does not follow input depth.
    // Each awaiting task owns its child frame until the parent resumes. The
    // linked stack only borrows frames for the duration of run().
    template<class T>
    class StackTask {
    public:
        struct promise_type {
            StackTaskFrame frame;
            std::optional<T> result;
            std::exception_ptr exception;

            StackTask get_return_object() {
                auto handle = Handle::from_promise(*this);
                frame.handle = handle;
                return handle;
            }
            std::suspend_always initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_value(T value) { result.emplace(std::move(value)); }
            void unhandled_exception() noexcept { exception = std::current_exception(); }
        };

    private:
        using Handle = std::coroutine_handle<promise_type>;
        std::variant<T, Handle> value;

        StackTask(Handle handle) noexcept : value(handle) {}

    public:
        // A synchronous leaf can supply a value without allocating a frame.
        StackTask(T result) : value(std::in_place_type<T>, std::move(result)) {}
        StackTask(const StackTask &) = delete;
        StackTask &operator=(const StackTask &) = delete;

        ~StackTask() {
            if (auto *handle = std::get_if<Handle>(&value)) handle->destroy();
        }

        bool await_ready() const noexcept { return std::holds_alternative<T>(value); }

        template<class Parent>
        void await_suspend(std::coroutine_handle<Parent> parent) noexcept {
            auto &frame = std::get<Handle>(value).promise().frame;
            frame.parent = &parent.promise().frame;
            frame.top = frame.parent->top;
            *frame.top = &frame;
        }

        T await_resume() {
            if (auto *result = std::get_if<T>(&value)) return std::move(*result);
            auto &promise = std::get<Handle>(value).promise();
            if (promise.exception) std::rethrow_exception(promise.exception);
            return std::move(*promise.result);
        }

        T run() {
            if (!await_ready()) {
                auto *top = &std::get<Handle>(value).promise().frame;
                top->top = &top;
                while (top != nullptr) {
                    auto *frame = top;
                    frame->handle.resume();
                    if (frame->handle.done()) top = frame->parent;
                }
            }
            return await_resume();
        }
    };

}// namespace CHelper
