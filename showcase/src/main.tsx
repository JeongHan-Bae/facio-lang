import { createRoot } from 'react-dom/client';
import { BreakoutGame } from './breakout/BreakoutGame';
import './style.css';

function App() {
  return <main className="showcase-app">
    <BreakoutGame />
  </main>;
}

createRoot(document.getElementById('root')!).render(<App />);
