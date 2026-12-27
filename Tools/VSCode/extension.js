// Connects VS Code to the Suevite editor's script debugger, which speaks the Debug Adapter Protocol itself.
"use strict";

const fs = require("fs");
const os = require("os");
const path = require("path");
const vscode = require("vscode");

const defaultPort = 7421;

// Where Suevite keeps per-user data: Platform::GetUserDataDirectory in Suevite/Source/Suevite/Core/Platform.cpp.
function getUserDataDirectory() {
	if (process.env.SUEVITE_USER_DATA_DIR)
		return process.env.SUEVITE_USER_DATA_DIR;
	if (process.platform === "win32")
		return process.env.APPDATA;
	if (process.platform === "darwin")
		return path.join(os.homedir(), "Library", "Application Support");
	const data = process.env.XDG_DATA_HOME || "";
	return path.isAbsolute(data) ? data : path.join(os.homedir(), ".local", "share");
}

function readToken(port) {
	const file = path.join(getUserDataDirectory(), "SueviteEditor", "Automation", `${port}.token`);
	try {
		return fs.readFileSync(file, "utf8").trim();
	} catch (error) {
		throw new Error(`No Suevite editor has its script debugger on port ${port}. Start the editor first (its Help menu shows the port). ${error.message}`);
	}
}

exports.activate = (context) => {
	context.subscriptions.push(
		vscode.debug.registerDebugConfigurationProvider("suevite", {
			// F5 without a launch.json starts with an empty configuration.
			resolveDebugConfiguration(folder, configuration) {
				return { ...configuration, type: "suevite", request: "attach", name: configuration.name || "Attach to the Suevite editor", port: configuration.port || defaultPort };
			}
		}),
		vscode.debug.registerDebugAdapterDescriptorFactory("suevite", {
			createDebugAdapterDescriptor(session) {
				readToken(session.configuration.port);
				return new vscode.DebugAdapterServer(session.configuration.port, "127.0.0.1");
			}
		}),
		// The token goes into the message itself, not into the configuration, which VS Code shows to other extensions.
		vscode.debug.registerDebugAdapterTrackerFactory("suevite", {
			createDebugAdapterTracker(session) {
				return {
					onWillReceiveMessage(message) {
						if (message.type === "request" && message.command === "attach")
							message.arguments = { ...message.arguments, token: readToken(session.configuration.port) };
					}
				};
			}
		})
	);
};
