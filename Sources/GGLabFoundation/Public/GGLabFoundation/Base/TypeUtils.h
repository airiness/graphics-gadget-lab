#pragma once

#include "GGLabFoundation/Base/CoreMacros.h"

#include <cstddef>
#include <type_traits>

namespace gglab::utils
{
	template <typename T>
	concept Integer = std::is_integral_v<std::remove_cvref_t<T>>;

	template <typename T>
	concept UnsignedInteger = std::is_unsigned_v<std::remove_cvref_t<T>> && Integer<T>;

	template <typename T>
	concept Enum = std::is_enum_v<std::remove_cvref_t<T>>;

	template <Enum E> [[nodiscard]] constexpr std::underlying_type_t<E> ToUnderlying(E e) noexcept
	{
		return static_cast<std::underlying_type_t<E>>(e);
	}

	template <Enum E> [[nodiscard]] constexpr std::size_t ToIndex(E e) noexcept
	{
		using UT = std::underlying_type_t<E>;
		const UT value = ToUnderlying(e);

		if constexpr (std::is_signed_v<UT>)
		{
			GGLAB_ASSERT_MSG(value >= 0, "Enum value is negative; not valid as an array index.");
		}

		using UUT = std::make_unsigned_t<UT>;
		return static_cast<std::size_t>(static_cast<UUT>(value));
	}

	template <Enum E>
	[[nodiscard]] constexpr std::size_t ToIndexChecked(E e, E countSentinel) noexcept
	{
		const std::size_t index = ToIndex(e);
		const std::size_t count = ToIndex(countSentinel);
		GGLAB_ASSERT_MSG(index < count, "Enum index out of range.");
		return index;
	}

	template <Enum E>
	[[nodiscard]] constexpr std::size_t ToIndexChecked(E e) noexcept
		requires requires { E::Count; }
	{
		return ToIndexChecked(e, E::Count);
	}

	template <Enum E>
	[[nodiscard]] constexpr std::size_t EnumCount() noexcept
		requires requires { E::Count; }
	{
		return ToIndex(E::Count);
	}
}
