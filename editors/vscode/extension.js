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

// Localise le binaire `crux` en résolvant les liens symboliques (`fs.realpathSync`).
function findCruxBinary(context) {
    const cfg = vscode.workspace.getConfiguration('crux').get('compilerPath');
    if (cfg && fs.existsSync(cfg)) return cfg;
    try {
        const realExt = fs.realpathSync(context.extensionPath);
        const localBin = path.resolve(realExt, '..', '..', 'crux');
        if (fs.existsSync(localBin)) return localBin;
    } catch (_) {}
    if (vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders.length > 0) {
        const wsBin = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'crux');
        if (fs.existsSync(wsBin)) return wsBin;
    }
    return 'crux';
}

function activate(context) {
    const out = vscode.window.createOutputChannel('Crux LSP');
    const diagnostics = vscode.languages.createDiagnosticCollection('crux');
    context.subscriptions.push(out, diagnostics);

    const bin = findCruxBinary(context);
    out.appendLine(`[crux-lsp] Démarrage : ${bin} lsp`);
    lspProc = spawn(bin, ['lsp'], { stdio: ['pipe', 'pipe', 'pipe'] });
    lspProc.on('error', (err) => {
        out.appendLine(`[crux-lsp] Erreur de lancement (${bin}): ${err.message}`);
    });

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
            } catch (_) {}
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

    const changeTimers = new Map();
    const syncDocDebounced = (doc) => {
        if (doc.languageId !== 'crux') return;
        const key = doc.uri.toString();
        if (changeTimers.has(key)) clearTimeout(changeTimers.get(key));
        // Attend 350 ms après la dernière frappe avant de recalculer les erreurs
        changeTimers.set(key, setTimeout(() => {
            changeTimers.delete(key);
            syncDoc(doc, 'textDocument/didChange');
        }, 350));
    };

    vscode.workspace.textDocuments.forEach((doc) => syncDoc(doc, 'textDocument/didOpen'));
    context.subscriptions.push(
        vscode.workspace.onDidOpenTextDocument((doc) => syncDoc(doc, 'textDocument/didOpen')),
        vscode.workspace.onDidChangeTextDocument((e) => syncDocDebounced(e.document)),
        vscode.workspace.onDidSaveTextDocument((doc) => syncDoc(doc, 'textDocument/didChange'))
    );

    // 1. Autocomplétion contextuelle via `crux lsp`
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

    // 2. Hover (documentation au survol de la souris)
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

    // 3. Go to Definition (Ctrl+Clic)
    context.subscriptions.push(
        vscode.languages.registerDefinitionProvider('crux', {
            async provideDefinition(document, position) {
                const res = await requestLsp('textDocument/definition', {
                    textDocument: { uri: document.uri.toString() },
                    position: { line: position.line, character: position.character }
                });
                if (!res || !res.uri || !res.range) return null;
                const range = new vscode.Range(
                    res.range.start.line, res.range.start.character,
                    res.range.end.line, res.range.end.character
                );
                return new vscode.Location(vscode.Uri.parse(res.uri), range);
            }
        })
    );

    // 4. Outline (plan des symboles dans la barre latérale)
    context.subscriptions.push(
        vscode.languages.registerDocumentSymbolProvider('crux', {
            async provideDocumentSymbols(document) {
                const items = await requestLsp('textDocument/documentSymbol', {
                    textDocument: { uri: document.uri.toString() }
                });
                if (!Array.isArray(items)) return [];
                return items.map((s) => {
                    const r = new vscode.Range(s.range.start.line, s.range.start.character, s.range.end.line, s.range.end.character);
                    const sr = new vscode.Range(s.selectionRange.start.line, s.selectionRange.start.character, s.selectionRange.end.line, s.selectionRange.end.character);
                    return new vscode.DocumentSymbol(s.name, '', s.kind || vscode.SymbolKind.Function, r, sr);
                });
            }
        })
    );

    // 5. Signature Help (pop-up des paramètres pendant la frappe de `foo(`)
    context.subscriptions.push(
        vscode.languages.registerSignatureHelpProvider('crux', {
            async provideSignatureHelp(document, position) {
                const res = await requestLsp('textDocument/signatureHelp', {
                    textDocument: { uri: document.uri.toString() },
                    position: { line: position.line, character: position.character }
                });
                if (!res || !Array.isArray(res.signatures) || res.signatures.length === 0) return null;
                const help = new vscode.SignatureHelp();
                help.signatures = res.signatures.map((s) => new vscode.SignatureInformation(s.label));
                help.activeSignature = res.activeSignature || 0;
                help.activeParameter = res.activeParameter || 0;
                return help;
            }
        }, '(', ',')
    );

    // 6. Formatage automatique (Shift+Alt+F / Format On Save) via `crux fmt`
    context.subscriptions.push(
        vscode.languages.registerDocumentFormattingEditProvider('crux', {
            async provideDocumentFormattingEdits(document) {
                const edits = await requestLsp('textDocument/formatting', {
                    textDocument: { uri: document.uri.toString() }
                });
                if (!Array.isArray(edits) || edits.length === 0) return [];
                const fullRange = new vscode.Range(
                    document.positionAt(0),
                    document.positionAt(document.getText().length)
                );
                return [vscode.TextEdit.replace(fullRange, edits[0].newText)];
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
