-- pandoc filter for docs/*.md -> docx (docs/doc_writing_rules.md 1.2):
-- <br> inside table cells becomes a Word line break, the <style> line for HTML table borders is dropped
-- (the reference.docx table style draws the borders).
function RawInline(el)
  if el.format == "html" and el.text:match("^<br%s*/?>$") then
    return pandoc.LineBreak()
  end
end

function RawBlock(el)
  if el.format == "html" and el.text:match("^<style") then
    return {}
  end
end
