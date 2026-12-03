#pragma once

#include "Onyx/Core/Base.h"

namespace Onyx {

	// A frame or step duration in seconds (Hazel's Timestep). Deterministic code passes exact timesteps (the fixed step
	// of play.step and headless runs), never clock reads (Arch §14). A value type.
	class Timestep
	{
	public:
		constexpr Timestep(float seconds = 0.0f)
			: m_Seconds(seconds)
		{}

		constexpr operator float() const { return m_Seconds; }

		constexpr float GetSeconds() const { return m_Seconds; }
		constexpr float GetMilliseconds() const { return m_Seconds * 1000.0f; }
	private:
		float m_Seconds = 0.0f;
	};

}
