#include "Application/ApplicationLaunchOptions.h"
#include "Application/Content/DesktopApplicationContent.h"
#include "GGLabFoundation/String/StringUtils.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <string>
#include <system_error>

namespace gglab
{
	namespace
	{
		std::optional<ApplicationStartupDemo> ParseDemo(std::string_view value) noexcept
		{
			if (utils::EqualsAsciiIgnoreCase(value, "start") ||
				utils::EqualsAsciiIgnoreCase(value, "demo.start"))
			{
				return ApplicationStartupDemo::Start;
			}
			if (utils::EqualsAsciiIgnoreCase(value, "island") ||
				utils::EqualsAsciiIgnoreCase(value, "demo.playground.island"))
			{
				return ApplicationStartupDemo::Island;
			}
			if (utils::EqualsAsciiIgnoreCase(value, "atrium") ||
				utils::EqualsAsciiIgnoreCase(value, "demo.playground.coastalatrium"))
			{
				return ApplicationStartupDemo::CoastalAtrium;
			}
			if (utils::EqualsAsciiIgnoreCase(value, "lab") ||
				utils::EqualsAsciiIgnoreCase(value, "labhost") ||
				utils::EqualsAsciiIgnoreCase(value, "demo.labhost"))
			{
				return ApplicationStartupDemo::LabHost;
			}
			return std::nullopt;
		}

		template <typename T>
		[[nodiscard]] std::optional<T> ParseNumber(std::string_view value) noexcept
		{
			T result{};
			const char* end = value.data() + value.size();
			const auto [last, error] = std::from_chars(value.data(), end, result);
			if (value.empty() || error != std::errc{} || last != end)
			{
				return std::nullopt;
			}
			return result;
		}

		[[nodiscard]] bool IsValidSessionId(std::string_view value) noexcept
		{
			return !value.empty() && value.size() <= 64 &&
				std::ranges::all_of(value, [](char character)
					{
						return (character >= 'a' && character <= 'z') ||
							(character >= 'A' && character <= 'Z') ||
							(character >= '0' && character <= '9') || character == '-' ||
							character == '_';
					});
		}

		// Parses "<width>x<height>".
		[[nodiscard]] bool ParseWindowSize(
			std::string_view value, uint32_t& outWidth, uint32_t& outHeight) noexcept
		{
			constexpr uint32_t minimumExtent = 64;
			constexpr uint32_t maximumExtent = 16384;
			const size_t separator = value.find_first_of("xX");
			if (separator == std::string_view::npos)
			{
				return false;
			}
			const std::optional<uint32_t> width =
				ParseNumber<uint32_t>(value.substr(0, separator));
			const std::optional<uint32_t> height =
				ParseNumber<uint32_t>(value.substr(separator + 1));
			if (!width || !height || *width < minimumExtent || *height < minimumExtent ||
				*width > maximumExtent || *height > maximumExtent)
			{
				return false;
			}
			outWidth = *width;
			outHeight = *height;
			return true;
		}
	}

	ApplicationLaunchParseResult ParseApplicationLaunchOptions(
		std::span<const std::string_view> arguments) noexcept
	{
		ApplicationLaunchParseResult result{};
		bool demoSpecified = false;
		bool sessionLifetimeSpecified = false;
		// Capture detail options are collected first and require --capture-on-ready.
		ApplicationCaptureOnReadyOptions capture{};
		std::optional<std::filesystem::path> captureOutputDirectory;
		bool captureDetailSpecified = false;
		const auto requireValue = [&](size_t& index, std::string_view option) noexcept
			{
				if (++index >= arguments.size() || arguments[index].empty())
				{
					result.m_Error = std::format("Option '{}' requires a value.", option);
					return false;
				}
				return true;
			};
		for (size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string_view argument = arguments[index];
			if (argument == "--help" || argument == "-h")
			{
				result.m_ShowHelp = true;
				continue;
			}
			if (argument == "--validation")
			{
				if (result.m_Options.m_ValidationMode || !requireValue(index, argument))
				{
					result.m_Error = "Option '--validation' requires one mode and may only be specified once.";
					return result;
				}
				const std::string_view mode = arguments[index];
				if (mode == "off")
				{
					result.m_Options.m_ValidationMode = ApplicationValidationMode::Off;
				}
				else if (mode == "standard")
				{
					result.m_Options.m_ValidationMode = ApplicationValidationMode::Standard;
				}
				else if (mode == "gpu")
				{
					result.m_Options.m_ValidationMode = ApplicationValidationMode::Gpu;
				}
				else
				{
					result.m_Error = "Option '--validation' expects off, standard, or gpu.";
					return result;
				}
				continue;
			}
			if (argument == "--relative-mouse")
			{
				result.m_Options.m_StartWithRelativeMouse = true;
				continue;
			}
			if (argument == "--state-root")
			{
				if (!result.m_Options.m_StateRoot.empty() || ++index >= arguments.size())
				{
					result.m_Error = "Option '--state-root' requires one absolute directory and may only be specified once.";
					return result;
				}
				result.m_Options.m_StateRoot = std::filesystem::path(arguments[index]);
				if (!result.m_Options.m_StateRoot.is_absolute())
				{
					result.m_Error = "Option '--state-root' requires an absolute directory.";
					return result;
				}
				continue;
			}
			if (argument == "--no-devtools")
			{
				if (result.m_Options.m_DisableDevelopmentTools)
				{
					result.m_Error = "Option '--no-devtools' may only be specified once.";
					return result;
				}
				result.m_Options.m_DisableDevelopmentTools = true;
				continue;
			}
			if (argument == "--watch-nonfinite")
			{
				if (result.m_Options.m_WatchNonFinite)
				{
					result.m_Error = "Option '--watch-nonfinite' may only be specified once.";
					return result;
				}
				result.m_Options.m_WatchNonFinite = true;
				continue;
			}
			if (argument == "--rhi")
			{
				if (result.m_Options.m_RhiBackendSpecified)
				{
					result.m_Error = "Option '--rhi' may only be specified once.";
					return result;
				}
				if (++index >= arguments.size() || arguments[index].empty())
				{
					result.m_Error = "Option '--rhi' requires a backend name ('dx12' or 'vulkan').";
					return result;
				}
				if (utils::EqualsAsciiIgnoreCase(arguments[index], "dx12"))
				{
					result.m_Options.m_RhiBackend = RHIBackendType::DX12;
				}
				else if (utils::EqualsAsciiIgnoreCase(arguments[index], "vulkan"))
				{
					result.m_Options.m_RhiBackend = RHIBackendType::Vulkan;
				}
				else
				{
					result.m_Error = std::format(
						"Unknown RHI backend '{}'. Expected 'dx12' or 'vulkan'.",
						arguments[index]);
					return result;
				}
				result.m_Options.m_RhiBackendSpecified = true;
				continue;
			}
			if (argument == "--list-adapters")
			{
				if (result.m_Options.m_ListAdapters)
				{
					result.m_Error = "Option '--list-adapters' may only be specified once.";
					return result;
				}
				result.m_Options.m_ListAdapters = true;
				continue;
			}
			if (argument == "--adapter")
			{
				if (result.m_Options.m_AdapterSelector)
				{
					result.m_Error = "Option '--adapter' may only be specified once.";
					return result;
				}
				if (++index >= arguments.size() || arguments[index].empty())
				{
					result.m_Error =
						"Option '--adapter' requires an enumeration index or identity prefix.";
					return result;
				}
				result.m_Options.m_AdapterSelector = std::string(arguments[index]);
				continue;
			}
			if (argument == "--demo")
			{
				if (demoSpecified)
				{
					result.m_Error = "Option '--demo' may only be specified once.";
					return result;
				}
				if (++index >= arguments.size())
				{
					result.m_Error = "Option '--demo' requires a value.";
					return result;
				}
				const auto demo = ParseDemo(arguments[index]);
				if (!demo)
				{
					result.m_Error =
						std::format("Unknown demo '{}'. Expected 'start', 'island', 'atrium', or 'lab'.",
							arguments[index]);
					return result;
				}
				result.m_Options.m_StartupDemo = *demo;
				demoSpecified = true;
				continue;
			}
			if (argument == "--lab")
			{
				if (result.m_Options.m_StartupLabId)
				{
					result.m_Error = "Option '--lab' may only be specified once.";
					return result;
				}
				if (++index >= arguments.size() || arguments[index].empty())
				{
					result.m_Error = "Option '--lab' requires a non-empty Lab ID.";
					return result;
				}
				result.m_Options.m_StartupLabId = std::string(arguments[index]);
				continue;
			}
			if (argument == "--lab-parameter")
			{
#if GGLAB_DEVELOPMENT_BUILD
				if (!requireValue(index, argument))
				{
					return result;
				}
				const std::string_view assignment = arguments[index];
				const size_t separator = assignment.find('=');
				if (separator == 0 || separator == std::string_view::npos ||
					separator + 1 == assignment.size())
				{
					result.m_Error = std::format(
						"Option '--lab-parameter' expects <parameter-id>=<value>, got '{}'.",
						assignment);
					return result;
				}
				const std::string_view id = assignment.substr(0, separator);
				if (std::ranges::any_of(result.m_Options.m_StartupLabParameters,
					[id](const LabParameterAssignment& existing) { return existing.m_Id == id; }))
				{
					result.m_Error = std::format(
						"Option '--lab-parameter' assigns '{}' more than once.", id);
					return result;
				}
				result.m_Options.m_StartupLabParameters.push_back({
					.m_Id = std::string(id),
					.m_Value = std::string(assignment.substr(separator + 1)),
					});
				continue;
#else
				result.m_Error = "Option '--lab-parameter' is available only in Debug and Develop builds.";
				return result;
#endif
			}
			if (argument == "--inspect-runtime")
			{
				if (result.m_Options.m_InspectRuntime)
				{
					result.m_Error = "Option '--inspect-runtime' may only be specified once.";
					return result;
				}
				result.m_Options.m_InspectRuntime = true;
				continue;
			}

			if (argument == "--hidden")
			{
				if (result.m_Options.m_Hidden)
				{
					result.m_Error = "Option '--hidden' may only be specified once.";
					return result;
				}
				result.m_Options.m_Hidden = true;
				continue;
			}
			if (argument == "--window-size")
			{
				if (result.m_Options.m_WindowSizeSpecified)
				{
					result.m_Error = "Option '--window-size' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				if (!ParseWindowSize(arguments[index], result.m_Options.m_WindowWidth,
					result.m_Options.m_WindowHeight))
				{
					result.m_Error = std::format("Option '--window-size' expects "
						"<width>x<height> between 64 and 16384, got '{}'.", arguments[index]);
					return result;
				}
				result.m_Options.m_WindowSizeSpecified = true;
				continue;
			}
			if (argument == "--fixed-delta-time")
			{
				if (result.m_Options.m_FixedDeltaTimeSeconds)
				{
					result.m_Error = "Option '--fixed-delta-time' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				const std::optional<double> seconds = ParseNumber<double>(arguments[index]);
				if (!seconds || !(*seconds > 0.0 && *seconds <= 1.0))
				{
					result.m_Error = std::format(
						"Option '--fixed-delta-time' expects seconds in (0, 1], got '{}'.",
						arguments[index]);
					return result;
				}
				result.m_Options.m_FixedDeltaTimeSeconds = *seconds;
				continue;
			}
			if (argument == "--capture-on-ready")
			{
				if (captureOutputDirectory)
				{
					result.m_Error = "Option '--capture-on-ready' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				captureOutputDirectory = std::filesystem::path(arguments[index]);
				if (!captureOutputDirectory->is_absolute())
				{
					result.m_Error = "Option '--capture-on-ready' requires an absolute directory.";
					return result;
				}
				continue;
			}
			if (argument == "--capture-source")
			{
				if (!requireValue(index, argument))
				{
					return result;
				}
				if (utils::EqualsAsciiIgnoreCase(arguments[index], "scene"))
				{
					capture.m_Source = CaptureImageSource::Scene;
				}
				else if (utils::EqualsAsciiIgnoreCase(arguments[index], "composited"))
				{
					capture.m_Source = CaptureImageSource::Composited;
				}
				else
				{
					result.m_Error = std::format(
						"Unknown capture source '{}'. Expected 'scene' or 'composited'.",
						arguments[index]);
					return result;
				}
				captureDetailSpecified = true;
				continue;
			}
			if (argument == "--capture-settle-frames")
			{
				if (!requireValue(index, argument))
				{
					return result;
				}
				const std::optional<uint32_t> frames = ParseNumber<uint32_t>(arguments[index]);
				if (!frames || *frames > 10000)
				{
					result.m_Error = std::format(
						"Option '--capture-settle-frames' expects 0 to 10000, got '{}'.",
						arguments[index]);
					return result;
				}
				capture.m_SettleFrames = *frames;
				captureDetailSpecified = true;
				continue;
			}
			if (argument == "--capture-label")
			{
				if (!requireValue(index, argument))
				{
					return result;
				}
				capture.m_Label = std::string(arguments[index]);
				captureDetailSpecified = true;
				continue;
			}
			if (argument == "--capture-view")
			{
				if (!requireValue(index, argument))
				{
					return result;
				}
				capture.m_ReferenceViewId = std::string(arguments[index]);
				captureDetailSpecified = true;
				continue;
			}
			if (argument == "--capture-timeout")
			{
				if (!requireValue(index, argument))
				{
					return result;
				}
				const std::optional<double> seconds = ParseNumber<double>(arguments[index]);
				if (!seconds || !(*seconds > 0.0 && *seconds <= 86400.0))
				{
					result.m_Error = std::format(
						"Option '--capture-timeout' expects seconds in (0, 86400], got '{}'.",
						arguments[index]);
					return result;
				}
				capture.m_TimeoutSeconds = *seconds;
				captureDetailSpecified = true;
				continue;
			}

			if (argument == "--output-log")
			{
				if (!result.m_Options.m_OutputLog.empty())
				{
					result.m_Error = "Option '--output-log' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				result.m_Options.m_OutputLog = std::filesystem::path(arguments[index]);
				if (!result.m_Options.m_OutputLog.is_absolute())
				{
					result.m_Error = "Option '--output-log' requires an absolute file path.";
					return result;
				}
				continue;
			}
			if (argument == "--session")
			{
				if (result.m_Options.m_SessionId)
				{
					result.m_Error = "Option '--session' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				if (!IsValidSessionId(arguments[index]))
				{
					result.m_Error = std::format("Option '--session' expects 1 to 64 characters "
						"from [A-Za-z0-9_-], got '{}'.", arguments[index]);
					return result;
				}
				result.m_Options.m_SessionId = std::string(arguments[index]);
				continue;
			}
			if (argument == "--session-lifetime")
			{
				if (sessionLifetimeSpecified)
				{
					result.m_Error = "Option '--session-lifetime' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				const bool developer = utils::EqualsAsciiIgnoreCase(arguments[index], "developer");
				if (!developer && !utils::EqualsAsciiIgnoreCase(arguments[index], "automation"))
				{
					result.m_Error = "Option '--session-lifetime' expects automation or developer.";
					return result;
				}
				result.m_Options.m_SessionLifetime = developer ?
					ApplicationSessionLifetime::Developer : ApplicationSessionLifetime::Automation;
				sessionLifetimeSpecified = true;
				continue;
			}
			if (argument == "--idle-timeout")
			{
				if (result.m_Options.m_IdleTimeoutSpecified)
				{
					result.m_Error = "Option '--idle-timeout' may only be specified once.";
					return result;
				}
				if (!requireValue(index, argument))
				{
					return result;
				}
				const std::optional<double> seconds = ParseNumber<double>(arguments[index]);
				if (!seconds || !(*seconds > 0.0 && *seconds <= 604800.0))
				{
					result.m_Error = std::format(
						"Option '--idle-timeout' expects seconds in (0, 604800], got '{}'.",
						arguments[index]);
					return result;
				}
				result.m_Options.m_IdleTimeoutSeconds = *seconds;
				result.m_Options.m_IdleTimeoutSpecified = true;
				continue;
			}

			result.m_Error = std::format("Unknown option '{}'.", argument);
			return result;
		}

		if (captureOutputDirectory)
		{
			capture.m_OutputDirectory = *captureOutputDirectory;
			result.m_Options.m_CaptureOnReady = std::move(capture);
		}
		else if (captureDetailSpecified)
		{
			result.m_Error = "Capture options require '--capture-on-ready'.";
			return result;
		}
		if (result.m_Options.m_ValidationMode == ApplicationValidationMode::Gpu &&
			(result.m_Options.m_RhiBackend != RHIBackendType::DX12 || result.m_Options.m_ListAdapters))
		{
			result.m_Error = "GPU-based validation is supported only by the DX12 backend.";
			return result;
		}
		if (result.m_Options.m_IdleTimeoutSpecified && !result.m_Options.m_SessionId)
		{
			result.m_Error = "Option '--idle-timeout' requires '--session'.";
			return result;
		}
		if (sessionLifetimeSpecified && !result.m_Options.m_SessionId)
		{
			result.m_Error = "Option '--session-lifetime' requires '--session'.";
			return result;
		}
		if (result.m_Options.m_SessionLifetime == ApplicationSessionLifetime::Developer &&
			result.m_Options.m_IdleTimeoutSpecified)
		{
			result.m_Error = "Developer sessions cannot specify '--idle-timeout'.";
			return result;
		}
		if (result.m_Options.m_Hidden && result.m_Options.m_StartWithRelativeMouse)
		{
			result.m_Error = "Option '--hidden' cannot be combined with '--relative-mouse'.";
			return result;
		}

		if (result.m_Options.m_StartupLabId)
		{
			if (demoSpecified && result.m_Options.m_StartupDemo != ApplicationStartupDemo::LabHost)
			{
				result.m_Error =
					"Option '--lab' cannot be combined with a non-LabHost '--demo' value.";
				return result;
			}
			result.m_Options.m_StartupDemo = ApplicationStartupDemo::LabHost;
		}
		if (!result.m_Options.m_StartupLabParameters.empty())
		{
			if (demoSpecified && result.m_Options.m_StartupDemo != ApplicationStartupDemo::LabHost)
			{
				result.m_Error =
					"Option '--lab-parameter' cannot be combined with a non-LabHost '--demo' value.";
				return result;
			}
			result.m_Options.m_StartupDemo = ApplicationStartupDemo::LabHost;
		}
		if (result.m_Options.m_InspectRuntime &&
			(demoSpecified || result.m_Options.m_StartupLabId ||
				!result.m_Options.m_StartupLabParameters.empty() ||
				result.m_Options.m_StartWithRelativeMouse || result.m_Options.m_ValidationMode ||
				result.m_Options.m_DisableDevelopmentTools || result.m_Options.m_WatchNonFinite ||
				result.m_Options.m_ListAdapters ||
				result.m_Options.m_AdapterSelector || result.m_Options.m_Hidden ||
				result.m_Options.m_WindowSizeSpecified ||
				result.m_Options.m_FixedDeltaTimeSeconds || result.m_Options.m_CaptureOnReady ||
				result.m_Options.m_SessionId))
		{
			result.m_Error =
				"Option '--inspect-runtime' cannot be combined with interactive startup options.";
			return result;
		}
		if (result.m_Options.m_AdapterSelector && result.m_Options.m_ListAdapters)
		{
			result.m_Error = "Option '--adapter' cannot be combined with '--list-adapters'.";
			return result;
		}
		if (result.m_Options.m_ListAdapters && result.m_Options.m_RhiBackendSpecified &&
			result.m_Options.m_RhiBackend != RHIBackendType::Vulkan)
		{
			result.m_Error =
				"Option '--list-adapters' requires the Vulkan backend and cannot be combined with '--rhi dx12'.";
			return result;
		}
		if (result.m_Options.m_AdapterSelector &&
			(!result.m_Options.m_RhiBackendSpecified ||
				result.m_Options.m_RhiBackend != RHIBackendType::Vulkan))
		{
			result.m_Error =
				"Option '--adapter' requires an explicit '--rhi vulkan'.";
			return result;
		}
		return result;
	}

	std::string_view GetApplicationLaunchUsage() noexcept
	{
		return "Usage: GraphicsGadgetLab.exe [options]\n"
			"\n"
			"Options:\n"
			"  --demo <start|island|atrium|lab> Select the startup demo.\n"
			"  --lab <stable-lab-id>           Start LabHost with the requested Lab.\n"
			"  --lab-parameter <id>=<value>    Debug and Develop builds only: set a startup Lab parameter\n"
			"                                  before preparation (repeatable, strict).\n"
			"  --validation <off|standard|gpu> Override validation (gpu: DX12 only).\n"
			"  --relative-mouse                Start with a captured cursor for camera control.\n"
			"                                  Default: visible, uncaptured cursor (Absolute).\n"
			"  --state-root <absolute-path>    Store artifacts, caches and settings outside deployed inputs.\n"
			"  --no-devtools                   Disable optional desktop development tooling.\n"
			"  --rhi <dx12|vulkan>             Select the RHI backend (default: dx12).\n"
			"                                  Explicit 'vulkan' never falls back to DX12.\n"
			"  --list-adapters                 Enumerate Vulkan adapters with profile\n"
			"                                  evaluation and exit.\n"
			"  --adapter <index|prefix>        Select a Vulkan adapter by enumeration\n"
			"                                  index or device UUID/name prefix.\n"
			"                                  Requires --rhi vulkan.\n"
			"  --window-size <width>x<height>  Main window client size (default: 1920x1080).\n"
			"  --watch-nonfinite                Enable production-counter shader variants at startup.\n"
			"  --hidden                        Never show or activate the window; ignore input.\n"
			"                                  Implies --fixed-delta-time 1/60 unless set.\n"
			"  --fixed-delta-time <seconds>    Advance simulation time by a fixed step per frame.\n"
			"  --capture-on-ready <abs-dir>    Capture once after readiness and settling, then\n"
			"                                  exit (0: written, 2: failed, 3: timed out).\n"
			"  --capture-source <scene|composited>  Capture tap (default: scene).\n"
			"  --capture-settle-frames <n>     Ready frames before the capture (default: 8).\n"
			"  --capture-label <text>          Label recorded in the capture metadata.\n"
			"  --capture-view <id>             Restore this camera reference view first.\n"
			"  --capture-timeout <seconds>     Limit from the first frame (default: 120).\n"
			"  --session <id>                  Serve the session control protocol on\n"
			"                                  \\.\\pipe\\gglab-session-<id> ([A-Za-z0-9_-]).\n"
			"  --session-lifetime <mode>       automation (default) or developer (no idle exit).\n"
			"  --idle-timeout <seconds>        Exit an automation session after this long without a\n"
			"                                  control request (default: 900).\n"
			"  --output-log <absolute-file>    Write stdout and stderr to this file.\n"
			"  --inspect-runtime             Print effective runtime paths/backend as JSON and exit.\n"
			"  --help, -h                      Show this help text.\n"
			"Requires the Vulkan SDK 1.4.363.1 for Vulkan backend builds\n"
			"(GGLAB_ENABLE_VULKAN=1, the default).\n";
	}
}
