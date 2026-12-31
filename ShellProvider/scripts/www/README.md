# The terminal in a page

| File | What it is |
|---|---|
| `terminal.js` | the button in the corner and the lines that start the runtime; every page includes it |
| `terminal.css` | its look |
| `index.html` | a page that is only the terminal |

Every page of the site has it except a page that is only links or addresses (`/contact.html`): one line before `</body>`,

    <script src="/shell/terminal.js" defer></script>

Served at `/shell/`, beside `/wasm/` (`bin/wasm/`, what `ace wasm make` writes). `terminal.js` finds the loader from its own
address, `../wasm/etcs.js`, so the two stay side by side wherever they are put. `../shell_mounts.etcs` mounts both.

The server has to send `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp` over TLS or
from localhost: the runtime's threads share memory, and a browser gives a page shared memory only then. Without them the button
says so and nothing is fetched.

What a page loads is what its start script names: `loaders/WebStart.h`.
