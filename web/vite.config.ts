import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

// `npm run dev` (or ./web.ps1 -Dev) serves the page on :5173 with hot reload
// and passes /api through to hey-computer --serve. HC_WEB_PORT picks its port.
const backend = `http://127.0.0.1:${process.env.HC_WEB_PORT ?? "8766"}`;

export default defineConfig({
  plugins: [react()],
  server: {
    host: "127.0.0.1",
    port: 5173,
    strictPort: true,
    // changeOrigin: the backend only answers to its own Host name.
    proxy: { "/api": { target: backend, changeOrigin: true } },
  },
  build: { outDir: "dist", emptyOutDir: true },
});
