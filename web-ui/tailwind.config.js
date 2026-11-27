/** @type {import('tailwindcss').Config} */
export default {
  content: ['./index.html', './src/**/*.{ts,html}'],
  theme: {
    extend: {
      colors: {
        paper: {
          DEFAULT: 'var(--dc-paper)',
          subtle: 'var(--dc-paper-subtle)',
          elevated: 'var(--dc-paper-elevated)'
        },
        ink: {
          DEFAULT: 'var(--dc-ink)',
          muted: 'var(--dc-ink-muted)',
          faint: 'var(--dc-ink-faint)'
        },
        line: {
          DEFAULT: 'var(--dc-border)',
          strong: 'var(--dc-border-strong)'
        },
        accent: {
          DEFAULT: 'var(--dc-accent)',
          hover: 'var(--dc-accent-hover)',
          fg: 'var(--dc-accent-fg)',
          soft: 'var(--dc-accent-soft)'
        },
        amberdot: 'var(--dc-amber)',
        sagedot: 'var(--dc-sage)',
        danger: 'var(--dc-danger)',
        codebg: 'var(--dc-code-bg)'
      },
      borderRadius: {
        card: '18px'
      }
    }
  },
  plugins: []
};
