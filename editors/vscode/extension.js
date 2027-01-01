const vscode = require("vscode");

exports.activate = (context) => {
  context.subscriptions.push(
    vscode.debug.registerDebugAdapterDescriptorFactory("jazz", {
      createDebugAdapterDescriptor({ configuration }) {
        const { port = 25299, host = "127.0.0.1" } = configuration;
        return new vscode.DebugAdapterServer(port, host);
      },
    }),
  );
};
