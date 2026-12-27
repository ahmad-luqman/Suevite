#include "EditorLayer.h"

#include "Suevite/Core/CommandLine.h"
#include "Suevite/Core/EntryPoint.h"

namespace Suevite {

	class EditorApplication : public Application
	{
	public:
		EditorApplication(const ApplicationSpecification& specification, const EditorOptions& options)
			: Application(specification)
		{
			if (IsInitialized())
				PushLayer(new EditorLayer(options));
		}
	};

	// SueviteEditor [--project <dir>] [--port <n> | --no-server] [--debug-port <n>]
	Application* CreateApplication(const ApplicationCommandLineArgs& args)
	{
		const CommandLine commandLine(args.Arguments, { "project", "port", "debug-port", "gpu" });
		for (const std::string& error : commandLine.GetErrors())
			SV_CORE_ERROR("{}", error);

		EditorOptions options;
		options.ProjectPath = commandLine.GetValue("project").value_or("");
		if (!commandLine.GetPositional().empty() && options.ProjectPath.empty())
			options.ProjectPath = commandLine.GetPositional().front();
		const int64_t port = commandLine.GetInteger("port").value_or(AutomationServer::DefaultPort);
		if (port < 0 || port > 65535)
		{
			SV_CORE_ERROR("--port must be in [0, 65535]");
			return nullptr;
		}
		// Next to the automation port, so that two editors with ports of their own need no more options.
		const int64_t debugPort = commandLine.GetInteger("debug-port").value_or(commandLine.HasFlag("no-server") || port == 0 || port == 65535 ? 0 : port + 1);
		if (debugPort < 0 || debugPort > 65535)
		{
			SV_CORE_ERROR("--debug-port must be in [0, 65535]");
			return nullptr;
		}
		options.DebugPort = static_cast<uint16_t>(debugPort);
		options.AutomationPort = commandLine.HasFlag("no-server") ? 0 : static_cast<uint16_t>(port);

		ApplicationSpecification specification;
		specification.Name = "Suevite Editor";
		specification.GpuSelector = commandLine.GetValue("gpu").value_or("");
		specification.EnableImGui = true;
		specification.StartMaximized = true;
		return new EditorApplication(specification, options);
	}

}
