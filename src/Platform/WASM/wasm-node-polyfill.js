// polyfill browser globals for Node.js headless mode
if(typeof window === 'undefined') {
    var noop = function() {};
    globalThis.window = {
        location: { search: '', href: '', hostname: '' },
        addEventListener: noop,
        removeEventListener: noop,
        innerWidth: 1280,
        innerHeight: 720,
        devicePixelRatio: 1,
    };
    globalThis.document = {
        URL: '',
        createElement: function() { return { style: {} }; },
        getElementById: function() { return null; },
        querySelector: function() { return null; },
        addEventListener: noop,
        removeEventListener: noop,
        body: { appendChild: noop },
    };
    globalThis.screen = { width: 1280, height: 720 };
    globalThis.history = { replaceState: noop };

    // emrun's pre-js (injected after this file) checks `if(globalThis.window)`
    // and overrides Module['arguments'] with (empty) URL search params.
    // make Module['arguments'] always return process.argv so emrun can't clobber it.
    if(typeof process !== 'undefined') {
        Object.defineProperty(Module, 'arguments', {
            get: function() { return process.argv.slice(2); },
            set: noop,
            configurable: true,
        });

        // node has no XMLHttpRequest, which emscripten_fetch needs. with this one every request fails like it does
        // in an offline browser.
        globalThis.XMLHttpRequest = class {
            readyState = 0;
            status = 0;
            statusText = '';
            response = null;
            responseText = '';
            responseURL = '';
            open(method, url, async = true) {
                this.async = async;
                this.readyState = 1;
            }
            setRequestHeader() {}
            getAllResponseHeaders() { return ''; }
            send() {
                if(!this.async) throw new Error('Network is unavailable.');
                this.pending = setTimeout(() => this.finish('onerror'));
            }
            abort() {
                clearTimeout(this.pending);
                this.finish('onabort');
            }
            finish(event) {
                this.readyState = 4;
                this.onreadystatechange?.();
                this[event]?.();
            }
        };

        // non-blocking stdin line buffer for headless mode.
        // pthreads proxy all stdio to the main thread, so blocking reads from a
        // worker thread don't work in Node.js. instead, buffer lines here and
        // let C++ poll them from the main thread via EM_ASM.
        globalThis.__stdinLines = [];
        globalThis.__stdinEOF = false;
        var _partial = '';
        process.stdin.setEncoding('utf8');
        process.stdin.on('data', function(chunk) {
            var parts = ((_partial || '') + chunk).split('\n');
            _partial = parts.pop();  // last element is the incomplete line (or '' if chunk ended with \n)
            for(var i = 0; i < parts.length; i++) {
                globalThis.__stdinLines.push(parts[i]);
            }
        });
        process.stdin.on('end', function() {
            if(_partial.length > 0) {
                globalThis.__stdinLines.push(_partial);
                _partial = '';
            }
            globalThis.__stdinEOF = true;
        });
        process.stdin.resume();

    }
}

Module['preRun'] = Module['preRun'] || [];

// inject the browser's locale into the env so Environment::getDefaultLocale's POSIX chain
// (LANGUAGE -> LC_ALL -> LC_MESSAGES -> LANG) picks it up. navigator.language is e.g. "ja-JP";
// remap the dash to underscore so it matches the POSIX form i18n::load() expects.
// Node.js doesn't define navigator; it falls back to $LANG from process.env (usually unset,
// so the C++ side defaults to "en").
Module['preRun'].push(function() {
    if(typeof navigator !== 'undefined' && navigator.language) {
        ENV['LANGUAGE'] = navigator.language.replace('-', '_');
    }
});

Module.neomodKeepStorage = function() {
    if(Module.neomodKeepStorage.asked || typeof navigator === 'undefined' || !navigator.storage ||
       !navigator.storage.persist) {
        return;
    }
    Module.neomodKeepStorage.asked = true;
    navigator.storage.persist().then(function(kept) { console.log('persistent storage: ' + kept); });
};

// mount persistent filesystem at /persist/ before C++ starts
Module['preRun'].push(function() {
    FS.mkdir('/persist');
    if(typeof process !== 'undefined' && process.versions && process.versions.node) {
        // Node.js: use NODEFS backed by a host directory next to neomod.js
        var path = require('path');
        var fs = require('fs');
        var dataDir = path.join(path.dirname(process.argv[1]), 'neomod-data');
        fs.mkdirSync(dataDir, { recursive: true });
        FS.mount(NODEFS, { root: dataDir }, '/persist');
    } else {
        // browser: use IDBFS backed by IndexedDB
        // autoPersist drops the error. this hook reports each store to File.cpp instead.
        // the initial sync writes the stored files into the mount. the store queued by these writes can end before
        // the runtime is initialized.
        var syncfs = IDBFS.syncfs;
        IDBFS.syncfs = function(mount, populate, callback) {
            syncfs(mount, populate, function(err) {
                if(!populate) {
                    if(err) Module.neomodKeepStorage();
                    if(runtimeInitialized) _neomod_stored(!err);
                }
                callback(err);
            });
        };
        addRunDependency('persist-sync');
        FS.mount(IDBFS, { autoPersist: true }, '/persist');
        FS.syncfs(true, function(err) {
            if(err) console.error('IDBFS initial sync error:', err);
            removeRunDependency('persist-sync');
        });
        // best-effort final sync on tab close (autoPersist handles most cases)
        window.addEventListener('beforeunload', function() {
            FS.syncfs(false, function(e) { if(e) console.error('syncfs error:', e); });
        });
    }
});
