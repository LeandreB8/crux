const vscode = require('vscode');
const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');

let lspProc = null;
let nextId = 1;
const pending = new Map();
let recvBuffer = Buffer.alloc(0);

// Envoie une requête ou notification JSON-RPC au processus `crux lsp`.
function sendLsp(obj) {
    if (!lspProc || !lspProc.stdin.writable) return;
    const body = Buffer.from(JSON.stringify(obj), 'utf8');
    const header = Buffer.from(`Content-Length: ${body.length}\r\n\r\n`, 'utf8');
    lspProc.stdin.write(Buffer.concat([header, body]));
}

// Envoie une requête JSON-RPC et renvoie une Promise résolue à la réception de la réponse.
function requestLsp(method, params) {
    return new Promise((resolve) => {
        const id = nextId++;
        pending.set(id, resolve);
        sendLsp({ jsonrpc: '2.0', id, method, params });
        setTimeout(() => {
            if (pending.has(id)) {
                pending.delete(id);
                resolve(null);
            }
        }, 1500);
    });
}

// Localise le binaire `crux` (config utilisateur, puis racine du projet, puis PATH).
function findCruxBinary(context) {
    const cfg = vscode.workspace.getConfiguration('crux').get('compilerPath');
    if (cfg && fs.existsSync(cfg)) return cfg;
    const localBin = path.resolve(context.extensionPath, '..', '..', 'crux');
    if (fs.existsSync(localBin)) return localBin;
    return 'crux';
}

function activate(context) {
    const diagnostics = vscode.languages.createDiagnosticCollection('crux');
    context.subscriptions.push(diagnostics);

    const bin = findCruxBinary(context);
    lspProc = spawn(bin, ['lsp'], { stdio: ['pipe', 'pipe', 'pipe'] });

    lspProc.stdout.on('data', (chunk) => {
        recvBuffer = Buffer.concat([recvBuffer, chunk]);
        while (true) {
            const sep = recvBuffer.indexOf('\r\n\r\n');
            if (sep === -1) break;
            const headerStr = recvBuffer.slice(0, sep).toString('utf8');
            const m = /Content-Length:\s*(\d+)/i.exec(headerStr);
            if (!m) break;
            const len = parseInt(m[1], 10);
            const total = sep + 4 + len;
            if (recvBuffer.length < total) break;
            const jsonStr = recvBuffer.slice(sep + 4, total).toString('utf8');
            recvBuffer = recvBuffer.slice(total);

            try {
                const msg = JSON.parse(jsonStr);
                if (msg.id !== undefined && pending.has(msg.id)) {
                    const res = pending.get(msg.id);
                    pending.delete(msg.id);
                    res(msg.result);
                } else if (msg.method === 'textDocument/publishDiagnostics' && msg.params) {
                    const uri = vscode.Uri.parse(msg.params.uri);
                    const list = (msg.params.diagnostics || []).map((d) => {
                        const range = new vscode.Range(
                            d.range.start.line, d.range.start.character,
                            d.range.end.line, d.range.end.character
                        );
                        const diag = new vscode.Diagnostic(range, d.message, vscode.DiagnosticSeverity.Error);
                        diag.source = 'crux';
                        return diag;
                    });
                    diagnostics.set(uri, list);
                }
            } catch (_) {
                // Ignore un paquet JSON incomplet
            }
        }
    });

    requestLsp('initialize', { processId: process.pid, rootUri: null, capabilities: {} });

    const syncDoc = (doc, method) => {
        if (doc.languageId !== 'crux') return;
        if (method === 'textDocument/didOpen') {
            sendLsp({
                jsonrpc: '2.0',
                method,
                params: { textDocument: { uri: doc.uri.toString(), languageId: 'crux', version: doc.version, text: doc.getText() } }
            });
        } else {
            sendLsp({
                jsonrpc: '2.0',
                method,
                params: { textDocument: { uri: doc.uri.toString(), version: doc.version }, contentChanges: [{ text: doc.getText() }] }
            });
        }
    };

    vscode.workspace.textDocuments.forEach((doc) => syncDoc(doc, 'textDocument/didOpen'));
    context.subscriptions.push(
        vscode.workspace.onDidOpenTextDocument((doc) => syncDoc(doc, 'textDocument/didOpen')),
        vscode.workspace.onDidChangeTextDocument((e) => syncDoc(e.document, 'textDocument/didChange'))
    );

    // Autocomplétion contextuelle via `crux lsp`
    context.subscriptions.push(
        vscode.languages.registerCompletionItemProvider('crux', {
            async provideCompletionItems(document, position) {
                const items = await requestLsp('textDocument/completion', {
                    textDocument: { uri: document.uri.toString() },
                    position: { line: position.line, character: position.character }
                });
                if (!Array.isArray(items)) return [];
                return items.map((it) => {
                    const ci = new vscode.CompletionItem(it.label, it.kind || vscode.CompletionItemKind.Text);
                    if (it.detail) ci.detail = it.detail;
                    return ci;
                });
            }
        }, '.')
    );

    // Hover (survol de la souris) via `crux lsp`
    context.subscriptions.push(
        vscode.languages.registerHoverProvider('crux', {
            async provideHover(document, position) {
                const res = await requestLsp('textDocument/hover', {
                    textDocument: { uri: document.uri.toString() },
                    position: { line: position.line, character: position.character }
                });
                if (!res || !res.contents || !res.contents.value) return null;
                return new vscode.Hover(new vscode.MarkdownString(res.contents.value));
            }
        })
    );
}

function deactivate() {
    if (lspProc) {
        sendLsp({ jsonrpc: '2.0', method: 'exit' });
        lspProc.kill();
        lspProc = null;
    }
}

module.exports = { activate, deactivate };
