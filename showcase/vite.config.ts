import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';
export default defineConfig(({ mode }) => ({
  base: './',
  plugins: [react()],
  publicDir: mode === 'publish' ? process.env.SHOWCASE_PUBLIC_DIR : 'public',
}));
