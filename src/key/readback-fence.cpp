/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "readback-fence.hpp"

#include <graphics/graphics.h>
#include <util/platform.h>

#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <d3d11.h>
#define STAGEKIT_GL_CALL __stdcall
#else
#define STAGEKIT_GL_CALL
#endif

// OpenGL's public opaque sync type. Resolve just the three core 3.2 functions
// from the system driver already used by OBS, without linking another GL loader.
struct __GLsync;

namespace stagekit::smart_key {
namespace {

using GLFenceSync = __GLsync *(STAGEKIT_GL_CALL *)(unsigned int, unsigned int);
using GLClientWaitSync = unsigned int(STAGEKIT_GL_CALL *)(__GLsync *, unsigned int, uint64_t);
using GLDeleteSync = void(STAGEKIT_GL_CALL *)(__GLsync *);

constexpr unsigned int kSyncGpuCommandsComplete = 0x9117;
constexpr unsigned int kAlreadySignaled = 0x911A;
constexpr unsigned int kTimeoutExpired = 0x911B;
constexpr unsigned int kConditionSatisfied = 0x911C;

template<typename Function> Function function_at(void *address)
{
	// os_dlsym returns an object pointer on every OBS platform. Copy the native
	// address rather than using a function-type cast that MSVC warns about.
	Function function = nullptr;
	static_assert(sizeof(function) == sizeof(address));
	std::memcpy(&function, &address, sizeof(function));
	return function;
}

void *gl_function(void *module, const char *name)
{
	void *address = os_dlsym(module, name);
#ifdef _WIN32
	if (!address) {
		using GetProc = PROC(WINAPI *)(LPCSTR);
		const auto get_proc = function_at<GetProc>(os_dlsym(module, "wglGetProcAddress"));
		if (get_proc) {
			const PROC proc = get_proc(name);
			uintptr_t value = 0;
			static_assert(sizeof(value) == sizeof(proc));
			std::memcpy(&value, &proc, sizeof(value));
			// Some Windows drivers return these sentinels for missing functions.
			if (value > 3 && value != UINTPTR_MAX)
				std::memcpy(&address, &proc, sizeof(address));
		}
	}
#endif
	return address;
}

} // namespace

struct ReadbackFence::Impl {
	int backend = gs_get_device_type();
	void *device_identity = gs_get_device_obj();
	bool available = false;
	bool armed = false;
	State state = State::Failed;
	void *gl_module = nullptr;
	GLFenceSync gl_fence_sync = nullptr;
	GLClientWaitSync gl_client_wait_sync = nullptr;
	GLDeleteSync gl_delete_sync = nullptr;
	__GLsync *gl_sync = nullptr;
#ifdef _WIN32
	ID3D11Device *device = nullptr;
	ID3D11DeviceContext *context = nullptr;
	ID3D11Query *query = nullptr;
#endif

	Impl()
	{
		if (!device_identity)
			return;
#ifdef _WIN32
		if (backend == GS_DEVICE_DIRECT3D_11) {
			device = static_cast<ID3D11Device *>(device_identity);
			device->AddRef();
			device->GetImmediateContext(&context);
			available = context && make_query();
			return;
		}
#endif
		if (backend != GS_DEVICE_OPENGL)
			return;

#ifdef _WIN32
		gl_module = os_dlopen("opengl32.dll");
#elif defined(__APPLE__)
		gl_module = os_dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL");
#else
		gl_module = os_dlopen("libGL.so.1");
		if (!gl_module)
			gl_module = os_dlopen("libOpenGL.so.0");
#endif
		if (!gl_module)
			return;
		gl_fence_sync = function_at<GLFenceSync>(gl_function(gl_module, "glFenceSync"));
		gl_client_wait_sync = function_at<GLClientWaitSync>(gl_function(gl_module, "glClientWaitSync"));
		gl_delete_sync = function_at<GLDeleteSync>(gl_function(gl_module, "glDeleteSync"));
		available = gl_fence_sync && gl_client_wait_sync && gl_delete_sync;
	}

	~Impl()
	{
		reset();
#ifdef _WIN32
		if (query)
			query->Release();
		if (context)
			context->Release();
		if (device)
			device->Release();
#endif
		if (gl_module)
			os_dlclose(gl_module);
	}

	bool same_device() const { return backend == gs_get_device_type() && device_identity == gs_get_device_obj(); }

	State fail()
	{
		available = false;
		state = State::Failed;
		return state;
	}

#ifdef _WIN32
	bool make_query()
	{
		const D3D11_QUERY_DESC description = {D3D11_QUERY_EVENT, 0};
		return SUCCEEDED(device->CreateQuery(&description, &query));
	}
#endif

	void reset()
	{
		if (gl_sync) {
			// A replaced context has already lost its objects. Never pass an old
			// sync handle to a different context, even during teardown.
			if (same_device())
				gl_delete_sync(gl_sync);
			else
				available = false;
			gl_sync = nullptr;
		}
#ifdef _WIN32
		// A discarded pending query is released rather than reused while the
		// driver still owns its result. Completed queries can be used again.
		if (query && armed && state != State::Ready) {
			query->Release();
			query = nullptr;
		}
#endif
		armed = false;
		state = State::Failed;
	}

	bool insert()
	{
		if (!available || !same_device() || (armed && state != State::Ready)) {
			fail();
			return false;
		}
		reset();
#ifdef _WIN32
		if (backend == GS_DEVICE_DIRECT3D_11) {
			if (!query && !make_query()) {
				fail();
				return false;
			}
			context->End(query);
		} else
#endif
		{
			gl_sync = gl_fence_sync(kSyncGpuCommandsComplete, 0);
			if (!gl_sync) {
				fail();
				return false;
			}
		}
		armed = true;
		state = State::Pending;
		// Submit commands so the next tick can observe completion, including
		// when no display is presenting. Flush submits; it does not wait.
		gs_flush();
		return true;
	}

	State poll()
	{
		if (!available || !same_device())
			return fail();
		if (!armed)
			return State::Failed;
		if (state == State::Ready)
			return state;
#ifdef _WIN32
		if (backend == GS_DEVICE_DIRECT3D_11) {
			BOOL complete = FALSE;
			const HRESULT result =
				context->GetData(query, &complete, sizeof(complete), D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (result == S_FALSE || (result == S_OK && !complete))
				return State::Pending;
			if (result != S_OK)
				return fail();
			state = State::Ready;
			return state;
		}
#endif
		// Zero timeout and no flush flag: this call only checks the fence.
		const unsigned int result = gl_client_wait_sync(gl_sync, 0, 0);
		if (result == kTimeoutExpired)
			return State::Pending;
		if (result != kAlreadySignaled && result != kConditionSatisfied)
			return fail();
		state = State::Ready;
		return state;
	}
};

ReadbackFence::ReadbackFence() : impl_(std::make_unique<Impl>()) {}
ReadbackFence::~ReadbackFence() = default;

bool ReadbackFence::insert()
{
	return impl_->insert();
}

ReadbackFence::State ReadbackFence::poll()
{
	return impl_->poll();
}

void ReadbackFence::reset()
{
	impl_->reset();
}

bool ReadbackFence::supported() const
{
	return impl_->available;
}

} // namespace stagekit::smart_key

#undef STAGEKIT_GL_CALL
